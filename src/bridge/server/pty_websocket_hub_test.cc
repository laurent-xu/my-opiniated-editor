#include "src/bridge/server/pty_websocket_hub.h"

#include <sys/socket.h>

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "gtest/gtest.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/bridge/parent_pty_session.h"
#include "src/bridge/websocket_protocol.h"

namespace {

using namespace std::chrono_literals;

TEST(PtyWebsocketHubTest, ExitsReaderLoopCleanlyWhenParentExits) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = moe::bridge::ParentPtySession::start(
      {"/bin/sh", "-c", "exit 0"}, "", {.rows = 24, .cols = 80});
  moe::bridge::server::PtyWebsocketHub hub(
      *session, 20ms, [] { return true; }, [](std::string_view) {});

  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (!hub.reader_finished() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_TRUE(hub.reader_finished());
}

TEST(PtyWebsocketHubTest, SurvivesCorruptPaneViewFrameWithoutTerminating) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = moe::bridge::ParentPtySession::start(
      {"/bin/sh", "-c", R"(printf '\000\000\000\000' >&"$MOE_PARENT_VIEW_FD")"}, "",
      {.rows = 24, .cols = 80});
  moe::bridge::server::PtyWebsocketHub hub(
      *session, 20ms, [] { return true; }, [](std::string_view) {});

  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (!hub.reader_finished() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_TRUE(hub.reader_finished());
}

TEST(PtyWebsocketHubTest, RepliesToWebsocketPingWithMatchingPong) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = moe::bridge::ParentPtySession::start(
      {"/bin/sh", "-c", "sleep 5"}, "", {.rows = 24, .cols = 80});
  std::atomic<bool> keep_running{true};
  moe::bridge::server::PtyWebsocketHub hub(
      *session, 20ms, [&keep_running] { return keep_running.load(); }, [](std::string_view) {});

  std::array<int, 2> sockets{-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);
  moe::base::OwnedFileDescriptor peer{moe::base::FileDescriptor(sockets[1])};
  std::thread client_thread([&hub, fd = sockets[0]] {
    hub.serve_client(moe::base::OwnedFileDescriptor(moe::base::FileDescriptor(fd)));
  });

  std::string const ping_frame{'\x89', '\x84', '\x00', '\x00', '\x00', '\x00', 'p', 'i', 'n', 'g'};
  ASSERT_EQ(::send(peer.get().value(), ping_frame.data(), ping_frame.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(ping_frame.size()));

  std::optional<moe::bridge::WebsocketFrame> pong;
  for (int attempt = 0; attempt < 20; ++attempt) {
    std::optional<moe::bridge::WebsocketFrame> frame =
        moe::bridge::read_websocket_frame(peer.get());
    if (!frame.has_value()) {
      break;
    }
    if (frame->opcode == moe::bridge::WebsocketFrame::Opcode::PONG) {
      pong = std::move(frame);
      break;
    }
  }

  keep_running = false;
  peer.reset();
  client_thread.join();

  if (!pong.has_value()) {
    FAIL() << "expected PONG frame in reply to PING";
    return;
  }
  EXPECT_EQ(pong->payload, "ping");
}

TEST(PtyWebsocketHubTest, DiscardsOversizedStatusLineThroughNewlineAndRetainsLastValidStatus) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = moe::bridge::ParentPtySession::start(
      {"/bin/sh", "-c",
       R"(printf '{"type":"parent.status","seq":1}\n' >&"$MOE_PARENT_STATUS_FD"; )"
       R"(dd if=/dev/zero bs=1024 count=80 2>/dev/null | tr '\0' 'x' >&"$MOE_PARENT_STATUS_FD"; )"
       R"(printf '\n{"type":"parent.status","seq":2}\n' >&"$MOE_PARENT_STATUS_FD"; )"
       R"(sleep 1)"},
      "", {.rows = 24, .cols = 80});
  moe::bridge::server::PtyWebsocketHub hub(
      *session, 20ms, [] { return true; }, [](std::string_view) {});

  std::string observed_last;
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    observed_last = hub.latest_status();
    EXPECT_EQ(observed_last.find("xxxx"), std::string::npos) << observed_last;
    if (observed_last == R"({"type":"parent.status","seq":2})") {
      break;
    }
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(observed_last, R"({"type":"parent.status","seq":2})");
}

}  // namespace
