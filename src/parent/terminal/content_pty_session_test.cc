#include "src/parent/terminal/content_pty_session.h"

#include <fcntl.h>
#include <poll.h>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"

namespace {

using namespace std::chrono_literals;

std::string read_until_eof_or_marker(moe::parent::ContentPtySession const& session,
                                     std::string const& marker) {
  std::string output;
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    pollfd readable{.fd = session.file_descriptor().value(), .events = POLLIN, .revents = 0};
    int const ready = ::poll(&readable, 1, 50);
    if (ready <= 0) {
      continue;
    }
    std::optional<std::string> const chunk = session.read_available();
    if (!chunk.has_value()) {
      break;
    }
    output += *chunk;
    if (output.find(marker) != std::string::npos) {
      return output;
    }
  }
  return output;
}

TEST(ContentPtySessionTest, MarksMasterDescriptorCloseOnExecAndDoesNotLeakToSiblings) {
  std::unique_ptr<moe::parent::ContentPtySession> first = moe::parent::ContentPtySession::start(
      {"/bin/sh", "-c", "sleep 5"}, "", {.rows = 24, .cols = 80});
  int const first_fd = first->file_descriptor().value();
  int const first_flags = ::fcntl(first_fd, F_GETFD);
  ASSERT_GE(first_flags, 0);
  EXPECT_NE(first_flags & FD_CLOEXEC, 0);

  std::string const probe_command = "if [ -e /proc/self/fd/" + std::to_string(first_fd) +
                                    " ]; then echo LEAKED; else echo CLEAN; fi";
  std::unique_ptr<moe::parent::ContentPtySession> second = moe::parent::ContentPtySession::start(
      {"/bin/sh", "-c", probe_command}, "", {.rows = 24, .cols = 80});
  std::string const output = read_until_eof_or_marker(*second, "CLEAN");
  EXPECT_NE(output.find("CLEAN"), std::string::npos) << output;
  EXPECT_EQ(output.find("LEAKED"), std::string::npos) << output;
}

TEST(ContentPtySessionTest, EscalatesToSigkillWhenChildIgnoresSighup) {
  std::unique_ptr<moe::parent::ContentPtySession> session = moe::parent::ContentPtySession::start(
      {"/bin/sh", "-c", "trap '' HUP; printf READY; exec sleep 60"}, "", {.rows = 24, .cols = 80});
  std::string const ready = read_until_eof_or_marker(*session, "READY");
  ASSERT_NE(ready.find("READY"), std::string::npos);

  auto const started = std::chrono::steady_clock::now();
  session = nullptr;
  auto const elapsed = std::chrono::steady_clock::now() - started;
  EXPECT_LT(elapsed, 2s);
}

TEST(ContentPtySessionTest, WriteNonblockingChunkTransfersLargePayloadWithoutDeadlock) {
  std::unique_ptr<moe::parent::ContentPtySession> session = moe::parent::ContentPtySession::start(
      {"/bin/sh", "-c", "stty raw -echo; cat"}, "", {.rows = 24, .cols = 80});

  // 32 KiB exceeds typical 4 KiB Linux PTY line discipline buffers; interleaving chunked writes
  // with reads must complete cleanly without deadlocking.
  std::string payload;
  payload.reserve((std::size_t{32} * 1024U) + 16U);
  for (int i = 0; i < 1024; ++i) {
    payload.append("0123456789abcdef0123456789abcdef");
  }
  payload.append("__END_MARKER__");

  std::size_t write_offset = 0U;
  std::string echoed;
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline &&
         echoed.find("__END_MARKER__") == std::string::npos) {
    if (write_offset < payload.size()) {
      std::string_view const remaining(payload.data() + write_offset,
                                       payload.size() - write_offset);
      std::optional<std::size_t> const written = session->write_nonblocking_chunk(remaining);
      if (!written.has_value()) {
        FAIL() << "unexpected write_nonblocking_chunk error";
        return;
      }
      write_offset += *written;
    }
    pollfd readable{.fd = session->file_descriptor().value(), .events = POLLIN, .revents = 0};
    if (::poll(&readable, 1, 10) > 0 && (readable.revents & POLLIN) != 0) {
      std::optional<std::string> const chunk = session->read_available();
      if (chunk.has_value()) {
        echoed.append(*chunk);
      }
    }
  }
  EXPECT_EQ(write_offset, payload.size());
  EXPECT_NE(echoed.find("__END_MARKER__"), std::string::npos);
}

}  // namespace
