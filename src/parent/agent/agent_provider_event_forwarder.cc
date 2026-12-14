#include "src/parent/agent/agent_provider_event_forwarder.h"

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>

#include "google/protobuf/json/json.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/agent/provider_event_wire.pb.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_STDIN_PAYLOAD_BYTES = std::size_t{512} * std::size_t{1024};

std::string_view env_or_empty(char const* const name) {
  char const* const value = std::getenv(name);
  return value == nullptr ? std::string_view{} : std::string_view(value);
}

std::uint64_t parse_u64_or_zero(std::string_view const raw) {
  if (raw.empty()) {
    return 0U;
  }
  std::uint64_t value = 0U;
  auto const [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
  if (ec != std::errc{} || ptr != raw.data() + raw.size()) {
    return 0U;
  }
  return value;
}

void try_send_to_socket(std::filesystem::path const& socket_path, std::string_view const line) {
  std::string const path_string = socket_path.string();
  sockaddr_un address{};
  if (path_string.empty() || path_string.size() >= sizeof(address.sun_path)) {
    return;
  }
  int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return;
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};

  timeval timeout{.tv_sec = 0, .tv_usec = 250000};
  static_cast<void>(
      ::setsockopt(owned.get().value(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));

  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, path_string.data(), path_string.size());
  address.sun_path[path_string.size()] = '\0';

  if (::connect(owned.get().value(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    return;
  }

  std::string_view remaining = line;
  while (!remaining.empty()) {
    ssize_t const written =
        ::send(owned.get().value(), remaining.data(), remaining.size(), MSG_NOSIGNAL);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return;
    }
    remaining.remove_prefix(static_cast<std::size_t>(written));
  }
}

bool is_valid_provider_hook_payload(std::string_view const payload) {
  agent_wire::ProviderHookEnvelope envelope;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &envelope, options).ok()) {
    return false;
  }
  return !envelope.hook_event_name().empty() || !envelope.method().empty();
}

void try_send_verified_launch_ack(std::string_view const fifo_path, std::string_view const token) {
  if (fifo_path.empty() || token.empty()) {
    return;
  }
  std::string const path_str(fifo_path);
  int const fd = ::open(path_str.c_str(), O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    return;
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
  struct stat info{};
  if (::fstat(owned.get().value(), &info) != 0 || !S_ISFIFO(info.st_mode)) {
    return;
  }
  std::string line(token);
  line.push_back('\n');
  std::string_view remaining(line);
  while (!remaining.empty()) {
    ssize_t const written = ::write(owned.get().value(), remaining.data(), remaining.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return;
    }
    remaining.remove_prefix(static_cast<std::size_t>(written));
  }
}

}  // namespace

int run_agent_provider_event_forwarder(std::istream& input, std::ostream& output) {
  std::string_view const socket_path = env_or_empty("MOE_AGENT_EVENT_SOCKET");
  std::string_view const ack_fifo = env_or_empty("MOE_VERIFIED_LAUNCH_ACK_FIFO");
  std::string_view const ack_token = env_or_empty("MOE_VERIFIED_LAUNCH_ACK_TOKEN");
  bool const want_ack = !ack_fifo.empty() && !ack_token.empty();
  if (!socket_path.empty() || want_ack) {
    std::string payload;
    payload.reserve(4096U);
    std::array<char, 4096> chunk{};
    while (input && payload.size() < MAX_STDIN_PAYLOAD_BYTES) {
      std::size_t const room = MAX_STDIN_PAYLOAD_BYTES - payload.size();
      auto const to_read = static_cast<std::streamsize>(room < chunk.size() ? room : chunk.size());
      input.read(chunk.data(), to_read);
      auto const count = static_cast<std::size_t>(input.gcount());
      if (count == 0U) {
        break;
      }
      payload.append(chunk.data(), count);
    }

    if (!payload.empty()) {
      bool const valid_hook = want_ack && is_valid_provider_hook_payload(payload);
      if (!socket_path.empty()) {
        agent_wire::ForwardedProviderEvent message;
        message.set_launch_id(std::string(env_or_empty("MOE_AGENT_LAUNCH_ID")));
        message.set_provider(std::string(env_or_empty("MOE_AGENT_PROVIDER")));
        message.set_tray_key(std::string(env_or_empty("MOE_TRAY_KEY")));
        message.set_pane_id(parse_u64_or_zero(env_or_empty("MOE_PANE_ID")));
        message.set_payload(std::move(payload));

        std::string serialized;
        if (google::protobuf::json::MessageToJsonString(message, &serialized).ok()) {
          serialized.push_back('\n');
          try_send_to_socket(std::filesystem::path(socket_path), serialized);
        }
      }
      if (valid_hook) {
        try_send_verified_launch_ack(ack_fifo, ack_token);
      }
    }
  }

  output << "{}\n";
  output.flush();
  return 0;
}

}  // namespace moe::parent
