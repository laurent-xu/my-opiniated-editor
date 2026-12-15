#include "src/parent/ipc/workspace_ipc_client.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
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
constexpr std::size_t MAX_IPC_WIRE_LINE_BYTES = static_cast<std::size_t>(40U) * 1024U * 1024U;
constexpr std::size_t MAX_BRIDGE_BUFFER_BYTES = static_cast<std::size_t>(16U) * 1024U * 1024U;

bool has_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

bool set_nonblocking(int const fd) {
  int const flags = ::fcntl(fd, F_GETFL);
  return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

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
  std::array<char, 8192> chunk{};
  while (buffer.size() <= MAX_IPC_WIRE_LINE_BYTES) {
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

std::optional<std::string> register_cli_agent_launch(std::string_view const provider) {
  if (provider.empty()) {
    return std::nullopt;
  }
  char const* const tray_key = std::getenv("MOE_TRAY_KEY");
  char const* const pane_id_raw = std::getenv("MOE_PANE_ID");
  if (!has_env(tray_key) || !has_env(pane_id_raw)) {
    return std::nullopt;
  }
  std::uint64_t pane_id = 0U;
  std::string_view const pane_view(pane_id_raw);
  auto const [ptr, ec] =
      std::from_chars(pane_view.data(), pane_view.data() + pane_view.size(), pane_id);
  if (ec != std::errc{} || ptr != pane_view.data() + pane_view.size() || pane_id == 0U) {
    return std::nullopt;
  }

  std::optional<base::OwnedFileDescriptor> sock = connect_workspace_socket();
  if (!sock.has_value()) {
    return std::nullopt;
  }
  timeval timeout{.tv_sec = 0, .tv_usec = 250000};
  static_cast<void>(
      ::setsockopt(sock->get().value(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));
  static_cast<void>(
      ::setsockopt(sock->get().value(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));

  ipc_wire::IpcEnvelope req;
  req.set_op("register_cli_agent");
  req.set_req_id(1U);
  req.set_source(std::string(provider));
  req.set_tray_key(tray_key);
  req.set_pane_id(pane_id);
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(req, &json).ok()) {
    return std::nullopt;
  }
  json.push_back('\n');
  if (!write_all(sock->get().value(), json)) {
    return std::nullopt;
  }
  std::optional<std::string> const raw = read_line(sock->get().value());
  if (!raw.has_value()) {
    return std::nullopt;
  }
  ipc_wire::IpcEnvelope reply;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(*raw, &reply, options).ok() || !reply.ok() ||
      reply.text().empty()) {
    return std::nullopt;
  }
  return reply.text();
}

namespace {

std::optional<IpcJsonResult> send_json_rpc(ipc_wire::IpcEnvelope const& request,
                                           int const timeout_seconds) {
  std::optional<base::OwnedFileDescriptor> sock = connect_workspace_socket();
  if (!sock.has_value()) {
    return std::nullopt;
  }
  timeval timeout{.tv_sec = timeout_seconds, .tv_usec = 0};
  static_cast<void>(
      ::setsockopt(sock->get().value(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)));
  static_cast<void>(
      ::setsockopt(sock->get().value(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));

  std::string json;
  if (!google::protobuf::json::MessageToJsonString(request, &json).ok()) {
    return IpcJsonResult{.ok = false, .json = {}, .error = "Failed to serialize IPC request"};
  }
  json.push_back('\n');
  if (!write_all(sock->get().value(), json)) {
    return std::nullopt;
  }
  std::optional<std::string> const raw = read_line(sock->get().value());
  if (!raw.has_value()) {
    return std::nullopt;
  }
  ipc_wire::IpcEnvelope reply;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(*raw, &reply, options).ok()) {
    return IpcJsonResult{.ok = false, .json = {}, .error = "Invalid IPC reply"};
  }
  return IpcJsonResult{.ok = reply.ok(), .json = reply.text(), .error = reply.error()};
}

}  // namespace

std::optional<IpcJsonResult> send_ledger_list_ipc(LedgerListIpcRequest const& request) {
  ipc_wire::IpcEnvelope req;
  req.set_op("ledger_list");
  req.set_req_id(1U);
  if (request.status.has_value()) {
    req.set_status(*request.status);
  }
  if (request.repository_root.has_value()) {
    req.set_repository_root(*request.repository_root);
  }
  return send_json_rpc(req, 5);
}

std::optional<IpcJsonResult> send_ledger_add_ipc(LedgerAddIpcRequest const& request) {
  ipc_wire::IpcEnvelope req;
  req.set_op("ledger_add");
  req.set_req_id(1U);
  req.set_title(request.title);
  req.set_details(request.details);
  req.set_repository_root(request.repository_root);
  req.set_branch(request.suggested_branch);
  for (std::string const& tag : request.tags) {
    req.add_tags(tag);
  }
  for (LedgerPriorityScoreIpcEntry const& entry : request.priority_scores) {
    ipc_wire::IpcPriorityScore* const wire = req.add_priority_scores();
    wire->set_scorer(entry.scorer);
    wire->set_score(entry.score);
  }
  req.set_source(request.created_by);
  return send_json_rpc(req, 5);
}

std::optional<IpcJsonResult> send_ledger_update_ipc(LedgerUpdateIpcRequest const& request) {
  ipc_wire::IpcEnvelope req;
  req.set_op("ledger_update");
  req.set_req_id(1U);
  req.set_item_id(request.item_id);
  if (request.title.has_value()) {
    req.set_title(*request.title);
  }
  if (request.details.has_value()) {
    req.set_details(*request.details);
  }
  if (request.repository_root.has_value()) {
    req.set_repository_root(*request.repository_root);
  }
  if (request.suggested_branch.has_value()) {
    req.set_branch(*request.suggested_branch);
  }
  if (request.tags.has_value()) {
    req.set_replace_tags(true);
    for (std::string const& tag : *request.tags) {
      req.add_tags(tag);
    }
  }
  if (request.status.has_value()) {
    req.set_status(*request.status);
  }
  for (LedgerPriorityScoreIpcEntry const& entry : request.set_priority_scores) {
    ipc_wire::IpcPriorityScore* const wire = req.add_priority_scores();
    wire->set_scorer(entry.scorer);
    wire->set_score(entry.score);
  }
  for (std::string const& scorer : request.clear_priority_scores) {
    req.add_clear_scorers(scorer);
  }
  return send_json_rpc(req, 5);
}

std::optional<IpcJsonResult> send_ledger_delete_ipc(std::string_view const item_id) {
  ipc_wire::IpcEnvelope req;
  req.set_op("ledger_delete");
  req.set_req_id(1U);
  req.set_item_id(std::string(item_id));
  return send_json_rpc(req, 5);
}

std::optional<IpcJsonResult> send_list_workspace_ipc() {
  ipc_wire::IpcEnvelope req;
  req.set_op("list_workspace");
  req.set_req_id(1U);
  return send_json_rpc(req, 5);
}

std::optional<IpcJsonResult> send_spawn_agent_ipc(SpawnAgentIpcRequest const& request) {
  ipc_wire::IpcEnvelope req;
  req.set_op("spawn_agent");
  req.set_req_id(1U);
  req.set_repository_root(request.repository_root);
  req.set_branch(request.branch);
  req.set_target_tray_key(request.target_tray_key);
  req.set_provider(request.provider);
  req.set_dispatch_mode(request.dispatch_mode);
  req.set_prompt(request.prompt);
  req.set_item_id(request.ledger_item_id);
  req.set_focus(request.focus);
  req.set_source(request.caller_provider);
  req.set_tray_key(request.caller_tray_key);
  if (request.caller_pane_id.has_value()) {
    req.set_pane_id(request.caller_pane_id->value());
  }
  req.set_spawn_depth(request.caller_spawn_depth);
  return send_json_rpc(req, 10);
}

std::optional<IpcJsonResult> send_set_repository_nickname_ipc(
    RepositoryNicknameIpcRequest const& request) {
  ipc_wire::IpcEnvelope req;
  req.set_op("set_repository_nickname");
  req.set_req_id(1U);
  req.set_repository_root(request.repository_root);
  req.set_nickname(request.nickname);
  return send_json_rpc(req, 5);
}

std::optional<IpcJsonResult> send_review_reply_ipc(ReviewReplyIpcRequest const& request) {
  ipc_wire::IpcEnvelope req;
  req.set_op("review_reply");
  req.set_req_id(1U);
  if (!request.caller_tray_key.empty()) {
    req.set_tray_key(request.caller_tray_key);
  } else if (char const* const tray_key = std::getenv("MOE_TRAY_KEY"); has_env(tray_key)) {
    req.set_tray_key(tray_key);
  }
  if (request.caller_pane_id.has_value()) {
    req.set_pane_id(request.caller_pane_id->value());
  } else if (char const* const pane_raw = std::getenv("MOE_PANE_ID"); has_env(pane_raw)) {
    std::uint64_t parsed_pane = 0U;
    std::string_view const pane_view(pane_raw);
    auto const [ptr, ec] =
        std::from_chars(pane_view.data(), pane_view.data() + pane_view.size(), parsed_pane);
    if (ec == std::errc{} && ptr == pane_view.data() + pane_view.size() && parsed_pane > 0U) {
      req.set_pane_id(parsed_pane);
    }
  }
  ipc_wire::IpcReviewReply* const payload = req.mutable_review_reply();
  payload->set_session_id(request.session_id);
  payload->set_checkpoint_id(request.checkpoint_id);
  payload->set_pass_number(request.pass_number);
  if (request.kind == "fixed") {
    payload->set_kind(ipc_wire::IpcReviewReply::KIND_FIXED);
  } else if (request.kind == "rebuttal") {
    payload->set_kind(ipc_wire::IpcReviewReply::KIND_REBUTTAL);
  } else if (request.kind == "need_user") {
    payload->set_kind(ipc_wire::IpcReviewReply::KIND_NEED_USER);
  }
  payload->set_summary(request.summary);
  for (ReviewFindingStanceIpcEntry const& st : request.finding_stances) {
    ipc_wire::IpcReviewFindingStance* const wire_st = payload->add_finding_stances();
    wire_st->set_finding_id(st.finding_id);
    wire_st->set_resolution_revision(st.resolution_revision);
    if (st.stance == "support") {
      wire_st->set_stance(ipc_wire::IpcReviewFindingStance::STANCE_SUPPORT);
    } else if (st.stance == "dissent") {
      wire_st->set_stance(ipc_wire::IpcReviewFindingStance::STANCE_DISSENT);
    }
    wire_st->set_rationale(st.rationale);
  }
  for (std::string const& ref : request.refs) {
    payload->add_refs(ref);
  }
  for (std::string const& test_entry : request.tests_run) {
    payload->add_tests_run(test_entry);
  }
  return send_json_rpc(req, 10);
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

  std::signal(SIGPIPE, SIG_IGN);
  int const sock_fd = sock->get().value();
  static_cast<void>(set_nonblocking(STDIN_FILENO));
  static_cast<void>(set_nonblocking(STDOUT_FILENO));
  static_cast<void>(set_nonblocking(sock_fd));

  std::string stdin_to_sock = std::move(reg_json);
  std::string sock_to_stdout;
  bool sock_eof = false;
  std::array<char, 8192> buffer{};

  while (true) {
    if (sock_eof && sock_to_stdout.empty()) {
      return 0;
    }
    short const stdin_events =
        (!sock_eof && stdin_to_sock.size() < MAX_BRIDGE_BUFFER_BYTES) ? POLLIN : 0;
    short const stdout_events = !sock_to_stdout.empty() ? POLLOUT : 0;
    short sock_events = 0;
    if (!sock_eof && sock_to_stdout.size() < MAX_BRIDGE_BUFFER_BYTES) {
      sock_events = static_cast<short>(sock_events | POLLIN);
    }
    if (!sock_eof && !stdin_to_sock.empty()) {
      sock_events = static_cast<short>(sock_events | POLLOUT);
    }
    std::array<pollfd, 3> fds{
        pollfd{.fd = stdin_events != 0 ? STDIN_FILENO : -1, .events = stdin_events, .revents = 0},
        pollfd{
            .fd = stdout_events != 0 ? STDOUT_FILENO : -1, .events = stdout_events, .revents = 0},
        pollfd{.fd = sock_events != 0 ? sock_fd : -1, .events = sock_events, .revents = 0},
    };
    int const ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), -1);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      return 0;
    }

    if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      while (stdin_to_sock.size() < MAX_BRIDGE_BUFFER_BYTES) {
        ssize_t const count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
        if (count > 0) {
          stdin_to_sock.append(buffer.data(), static_cast<std::size_t>(count));
          continue;
        }
        if (count == 0) {
          return 0;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
          break;
        }
        if (errno == EINTR) {
          continue;
        }
        return 0;
      }
    }

    if ((fds[2].revents & POLLOUT) != 0 || (!sock_eof && !stdin_to_sock.empty())) {
      while (!stdin_to_sock.empty()) {
        ssize_t const written =
            ::send(sock_fd, stdin_to_sock.data(), stdin_to_sock.size(), MSG_NOSIGNAL);
        if (written > 0) {
          stdin_to_sock.erase(0U, static_cast<std::size_t>(written));
          continue;
        }
        if (written < 0 && errno == EINTR) {
          continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          break;
        }
        return 0;
      }
    }

    if ((fds[2].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      while (sock_to_stdout.size() < MAX_BRIDGE_BUFFER_BYTES) {
        ssize_t const count = ::read(sock_fd, buffer.data(), buffer.size());
        if (count > 0) {
          sock_to_stdout.append(buffer.data(), static_cast<std::size_t>(count));
          continue;
        }
        if (count == 0) {
          sock_eof = true;
          break;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
          break;
        }
        if (errno == EINTR) {
          continue;
        }
        return 0;
      }
    }

    if ((fds[1].revents & (POLLOUT | POLLERR | POLLHUP)) != 0 || !sock_to_stdout.empty()) {
      if ((fds[1].revents & (POLLERR | POLLHUP)) != 0) {
        return 0;
      }
      while (!sock_to_stdout.empty()) {
        ssize_t const written =
            ::write(STDOUT_FILENO, sock_to_stdout.data(), sock_to_stdout.size());
        if (written > 0) {
          sock_to_stdout.erase(0U, static_cast<std::size_t>(written));
          continue;
        }
        if (written < 0 && errno == EINTR) {
          continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          break;
        }
        return 0;
      }
    }
  }
}

}  // namespace moe::parent
