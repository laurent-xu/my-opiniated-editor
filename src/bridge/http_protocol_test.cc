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

}  // namespace
