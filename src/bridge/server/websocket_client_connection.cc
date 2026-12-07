#include "src/bridge/server/websocket_client_connection.h"

#include <sys/socket.h>
#include <sys/time.h>

#include <chrono>
#include <exception>
#include <mutex>
#include <utility>

#include "src/bridge/websocket_protocol.h"

namespace moe::bridge::server {

WebsocketClientConnection::WebsocketClientConnection(base::OwnedFileDescriptor client_descriptor,
                                                     std::chrono::milliseconds const send_timeout)
    : client(std::move(client_descriptor)) {
  if (client.get().is_valid() && send_timeout.count() > 0) {
    auto const seconds = std::chrono::duration_cast<std::chrono::seconds>(send_timeout);
    auto const microseconds =
        std::chrono::duration_cast<std::chrono::microseconds>(send_timeout - seconds);
    timeval const timeout{
        .tv_sec = static_cast<time_t>(seconds.count()),
        .tv_usec = static_cast<suseconds_t>(microseconds.count()),
    };
    static_cast<void>(
        ::setsockopt(client.get().value(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));
  }
}

base::FileDescriptor WebsocketClientConnection::file_descriptor() const { return client.get(); }

bool WebsocketClientConnection::send_binary(std::string_view const payload) {
  std::scoped_lock const lock(send_mutex);
  try {
    send_websocket_frame(client.get(), WebsocketFrame::Opcode::BINARY, payload);
    return true;
  } catch (std::exception const&) {
    return false;
  }
}

}  // namespace moe::bridge::server
