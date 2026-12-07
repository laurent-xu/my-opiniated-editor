#include "src/bridge/websocket_protocol.h"

#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "gtest/gtest.h"
#include "src/base/file_descriptor.h"

namespace {

std::string build_client_frame(bool const fin, std::uint8_t const opcode,
                               std::string_view const payload) {
  std::string frame;
  frame.push_back(static_cast<char>((fin ? 0x80U : 0x00U) | (opcode & 0x0FU)));
  frame.push_back(static_cast<char>(0x80U | payload.size()));
  std::array<std::uint8_t, 4> const mask{0x12U, 0x34U, 0x56U, 0x78U};
  for (std::uint8_t const byte : mask) {
    frame.push_back(static_cast<char>(byte));
  }
  for (std::size_t index = 0; index < payload.size(); ++index) {
    frame.push_back(static_cast<char>(static_cast<std::uint8_t>(payload[index]) ^ mask[index % 4]));
  }
  return frame;
}

TEST(WebsocketProtocolTest, ReassemblesFragmentedFrames) {
  std::array<int, 2> sockets{-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);

  std::string const fragments = build_client_frame(false, 0x2U, "hello ") +
                                build_client_frame(false, 0x0U, "fragmented ") +
                                build_client_frame(true, 0x0U, "world");
  ASSERT_EQ(::send(sockets[1], fragments.data(), fragments.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(fragments.size()));

  std::optional<moe::bridge::WebsocketFrame> const frame =
      moe::bridge::read_websocket_frame(moe::base::FileDescriptor(sockets[0]));

  static_cast<void>(::close(sockets[0]));
  static_cast<void>(::close(sockets[1]));

  if (!frame.has_value()) {
    FAIL() << "expected reassembled websocket frame";
    return;
  }
  EXPECT_EQ(frame->opcode, moe::bridge::WebsocketFrame::Opcode::BINARY);
  EXPECT_EQ(frame->payload, "hello fragmented world");
}

TEST(WebsocketProtocolTest, RejectsUnexpectedContinuationFrame) {
  std::array<int, 2> sockets{-1, -1};
  ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);

  std::string const invalid = build_client_frame(true, 0x0U, "orphan");
  ASSERT_EQ(::send(sockets[1], invalid.data(), invalid.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(invalid.size()));

  EXPECT_THROW(
      static_cast<void>(moe::bridge::read_websocket_frame(moe::base::FileDescriptor(sockets[0]))),
      std::runtime_error);

  static_cast<void>(::close(sockets[0]));
  static_cast<void>(::close(sockets[1]));
}

}  // namespace
