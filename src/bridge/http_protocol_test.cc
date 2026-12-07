#include "src/bridge/http_protocol.h"

#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <optional>
#include <stdexcept>
#include <string>

#include "gtest/gtest.h"
#include "src/base/file_descriptor.h"

namespace {

TEST(HttpProtocolTest, FindsHeaderValueCaseInsensitively) {
  moe::bridge::HttpRequest const request{
      .method = "GET",
      .path = "/ws",
      .raw_headers =
          "GET /ws HTTP/1.1\r\nSec-Websocket-Key:\t tailscale-key\r\nConnection: Upgrade\r\n\r\n",
  };

  std::optional<std::string> const value = moe::bridge::header_value(request, "Sec-WebSocket-Key");

  EXPECT_EQ(value, std::optional<std::string>("tailscale-key"));
}

TEST(HttpProtocolTest, StopsReadingIdleSocketWhenContinuePredicateTurnsFalse) {
  std::array<int, 2> sockets{-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);

  EXPECT_THROW(static_cast<void>(moe::bridge::read_http_request(
                   moe::base::FileDescriptor(sockets[0]), [] { return false; })),
               std::runtime_error);

  static_cast<void>(::close(sockets[0]));
  static_cast<void>(::close(sockets[1]));
}

TEST(HttpProtocolTest, LeavesPipelinedBytesUnreadPastHeaderTerminator) {
  std::array<int, 2> sockets{-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);

  std::string const payload =
      "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n\r\nPIPELINED";
  ASSERT_EQ(::send(sockets[1], payload.data(), payload.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(payload.size()));

  moe::bridge::HttpRequest const request =
      moe::bridge::read_http_request(moe::base::FileDescriptor(sockets[0]));
  EXPECT_EQ(request.method, "GET");
  EXPECT_EQ(request.path, "/ws");
  EXPECT_EQ(request.raw_headers,
            "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n\r\n");

  std::array<char, 16> trailing{};
  ssize_t const count = ::recv(sockets[0], trailing.data(), trailing.size(), 0);
  ASSERT_EQ(count, 9);
  EXPECT_EQ(std::string(trailing.data(), static_cast<std::size_t>(count)), "PIPELINED");

  static_cast<void>(::close(sockets[0]));
  static_cast<void>(::close(sockets[1]));
}

}  // namespace
