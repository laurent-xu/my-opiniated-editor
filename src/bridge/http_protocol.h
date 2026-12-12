#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "src/base/file_descriptor.h"

namespace moe::bridge {

struct HttpRequest {
  std::string method;
  std::string path;
  std::string raw_headers;
};

[[nodiscard]] HttpRequest read_http_request(base::FileDescriptor file_descriptor,
                                            std::function<bool()> const& continue_predicate = {});
[[nodiscard]] std::optional<std::string> header_value(HttpRequest const& request,
                                                      std::string const& header_name);
void send_http_response(base::FileDescriptor file_descriptor, std::string const& status,
                        std::string const& content_type, std::string const& body,
                        std::string_view extra_headers = {});

}  // namespace moe::bridge
