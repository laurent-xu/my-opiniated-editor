#include "src/parent/ipc/workspace_ipc_client.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#include "google/protobuf/json/json.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/ipc/workspace_ipc_wire.pb.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_CLIPBOARD_IO_BYTES = static_cast<std::size_t>(16U) * 1024U * 1024U;

bool has_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

std::optional<base::OwnedFileDescriptor> connect_workspace_socket() {
  char const* const path = std::getenv("MOE_WORKSPACE_SOCKET");
  if (!has_env(path)) {
    return std::nullopt;
  }
  sockaddr_un address{};
  if (std::strlen(path) >= sizeof(address.sun_path)) {
    return std::nullopt;
  }
  int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return std::nullopt;
  }
  base::OwnedFileDescriptor sock{base::FileDescriptor(fd)};
  address.sun_family = AF_UNIX;
  std::strncpy(address.sun_path, path, sizeof(address.sun_path) - 1U);
  if (::connect(sock.get().value(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    return std::nullopt;
  }
  return sock;
}

bool write_all(int const fd, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(fd, bytes.data(), bytes.size());
    if (written > 0) {
      bytes.remove_prefix(static_cast<std::size_t>(written));
      continue;
    }
    if (written < 0 && errno == EINTR) {
      continue;
    }
    return false;
  }
  return true;
}

std::optional<std::string> read_line(int const fd) {
  std::string buffer;
  std::array<char, 4096> chunk{};
  while (buffer.size() <= MAX_CLIPBOARD_IO_BYTES + 4096U) {
    ssize_t const count = ::read(fd, chunk.data(), chunk.size());
    if (count > 0) {
      buffer.append(chunk.data(), static_cast<std::size_t>(count));
      if (std::size_t const nl = buffer.find('\n'); nl != std::string::npos) {
        return buffer.substr(0U, nl);
      }
      continue;
    }
    if (count == 0) {
      return buffer.empty() ? std::nullopt : std::optional<std::string>(std::move(buffer));
    }
    if (errno == EINTR) {
      continue;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace

int run_clipboard_copy_command() {
  std::optional<base::OwnedFileDescriptor> sock = connect_workspace_socket();
  if (!sock.has_value()) {
    return 0;
  }
  std::string input;
  std::array<char, 8192> chunk{};
  while (input.size() <= MAX_CLIPBOARD_IO_BYTES) {
    ssize_t const count = ::read(STDIN_FILENO, chunk.data(), chunk.size());
    if (count > 0) {
      input.append(chunk.data(), static_cast<std::size_t>(count));
      continue;
    }
    if (count == 0) {
      break;
    }
    if (errno != EINTR) {
      return 1;
    }
  }
  if (input.empty()) {
    return 0;
  }

  ipc_wire::IpcEnvelope req;
  req.set_op("clipboard_copy");
  req.set_req_id(1U);
  req.set_source("editor");
  req.set_text(input);
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(req, &json).ok()) {
    return 1;
  }
  json.push_back('\n');
  if (!write_all(sock->get().value(), json)) {
    return 1;
  }
  static_cast<void>(read_line(sock->get().value()));
  return 0;
}

int run_clipboard_paste_command() {
  std::optional<base::OwnedFileDescriptor> sock = connect_workspace_socket();
  if (!sock.has_value()) {
    return 0;
  }
  ipc_wire::IpcEnvelope req;
  req.set_op("clipboard_paste");
  req.set_req_id(1U);
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(req, &json).ok()) {
    return 1;
  }
  json.push_back('\n');
  if (!write_all(sock->get().value(), json)) {
    return 1;
  }
  std::optional<std::string> const raw = read_line(sock->get().value());
  if (!raw.has_value()) {
    return 0;
  }
  ipc_wire::IpcEnvelope reply;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (google::protobuf::json::JsonStringToMessage(*raw, &reply, options).ok() && reply.ok()) {
    static_cast<void>(write_all(STDOUT_FILENO, reply.text()));
  }
  return 0;
}

int run_editor_bridge_command() {
  std::optional<base::OwnedFileDescriptor> sock = connect_workspace_socket();
  if (!sock.has_value()) {
    return 0;
  }
  char const* const tray_key = std::getenv("MOE_TRAY_KEY");
  char const* const pane_id_raw = std::getenv("MOE_PANE_ID");
  char const* const editor_kind = std::getenv("MOE_EDITOR_KIND");
  if (!has_env(tray_key) || !has_env(pane_id_raw)) {
    return 0;
  }
  std::uint64_t pane_id = 0U;
  std::string_view const pane_view(pane_id_raw);
  auto const [ptr, ec] =
      std::from_chars(pane_view.data(), pane_view.data() + pane_view.size(), pane_id);
  if (ec != std::errc{} || ptr != pane_view.data() + pane_view.size() || pane_id == 0U) {
    return 0;
  }

  ipc_wire::IpcEnvelope reg;
  reg.set_op("register_editor");
  reg.set_editor(has_env(editor_kind) ? editor_kind : "nvim");
  reg.set_tray_key(tray_key);
  reg.set_pane_id(pane_id);
  reg.set_pid(static_cast<int>(::getppid()));
  std::string reg_json;
  if (!google::protobuf::json::MessageToJsonString(reg, &reg_json).ok()) {
    return 1;
  }
  reg_json.push_back('\n');
  if (!write_all(sock->get().value(), reg_json)) {
    return 1;
  }

  std::array<char, 4096> buffer{};
  while (true) {
    std::array<pollfd, 2> fds{
        pollfd{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0},
        pollfd{.fd = sock->get().value(), .events = POLLIN, .revents = 0},
    };
    int const ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), -1);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      return 0;
    }
    if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      ssize_t const count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
      if (count <= 0) {
        return 0;
      }
      if (!write_all(sock->get().value(),
                     std::string_view(buffer.data(), static_cast<std::size_t>(count)))) {
        return 0;
      }
    }
    if ((fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      ssize_t const count = ::read(sock->get().value(), buffer.data(), buffer.size());
      if (count <= 0) {
        return 0;
      }
      if (!write_all(STDOUT_FILENO,
                     std::string_view(buffer.data(), static_cast<std::size_t>(count)))) {
        return 0;
      }
    }
  }
}

}  // namespace moe::parent
