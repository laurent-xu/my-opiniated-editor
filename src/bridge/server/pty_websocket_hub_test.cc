#include "src/bridge/server/pty_websocket_hub.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "gtest/gtest.h"
#include "src/bridge/parent_pty_session.h"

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

}  // namespace
