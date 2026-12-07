#pragma once

#include <chrono>
#include <mutex>
#include <string_view>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"

namespace moe::bridge::server {

class WebsocketClientConnection {
 public:
  static constexpr std::chrono::milliseconds DEFAULT_SEND_TIMEOUT{2000};

  explicit WebsocketClientConnection(base::OwnedFileDescriptor client_descriptor,
                                     std::chrono::milliseconds send_timeout = DEFAULT_SEND_TIMEOUT);

  [[nodiscard]] base::FileDescriptor file_descriptor() const;
  [[nodiscard]] bool send_binary(std::string_view payload);
  [[nodiscard]] bool send_pong(std::string_view payload);

 private:
  base::OwnedFileDescriptor client;
  std::mutex send_mutex;
};

}  // namespace moe::bridge::server
