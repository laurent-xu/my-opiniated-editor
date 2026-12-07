#include "src/bridge/server/websocket_client_connection.h"

#include <sys/socket.h>
#include <sys/time.h>

#include <array>
#include <chrono>
#include <string>

#include "gtest/gtest.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"

namespace {

using namespace std::chrono_literals;

TEST(WebsocketClientConnectionTest, ConfiguresSendTimeoutAndFailsOnStalledPeer) {
  std::array<int, 2> sockets{-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);
  moe::base::OwnedFileDescriptor peer{moe::base::FileDescriptor(sockets[1])};
  moe::bridge::server::WebsocketClientConnection connection(
      moe::base::OwnedFileDescriptor(moe::base::FileDescriptor(sockets[0])), 50ms);

  timeval configured{};
  socklen_t length = sizeof(configured);
  ASSERT_EQ(::getsockopt(connection.file_descriptor().value(), SOL_SOCKET, SO_SNDTIMEO, &configured,
                         &length),
            0);
  EXPECT_EQ(configured.tv_sec, 0);
  EXPECT_GT(configured.tv_usec, 0);

  std::string const chunk(65536, 'x');
  bool timed_out = false;
  for (int attempt = 0; attempt < 64; ++attempt) {
    if (!connection.send_binary(chunk)) {
      timed_out = true;
      break;
    }
  }
  EXPECT_TRUE(timed_out);
}

}  // namespace
