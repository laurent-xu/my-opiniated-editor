#include "src/parent/ipc/workspace_ipc_channel.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/parent/ipc/workspace_ipc_wire.pb.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_CLIENT_BUFFER_BYTES = static_cast<std::size_t>(40U) * 1024U * 1024U;
constexpr std::size_t MAX_EDITOR_PUSH_QUEUE_BYTES = static_cast<std::size_t>(10U) * 1024U * 1024U;
constexpr std::size_t MAX_ONE_SHOT_REPLY_QUEUE_BYTES =
    static_cast<std::size_t>(40U) * 1024U * 1024U;
constexpr std::size_t MAX_CONCURRENT_CLIENTS = 128U;
constexpr mode_t SOCKET_DIR_MODE = 0700;
constexpr mode_t SOCKET_FILE_MODE = 0600;
constexpr std::string_view SOCKET_DIR_PREFIX = "moe-ipc-XXXXXX";
constexpr std::string_view SOCKET_FILENAME = "w.sock";

[[noreturn]] void throw_errno(std::string const& operation) {
  int const error = errno;
  throw std::system_error(error, std::generic_category(), operation);
}

bool fits_unix_socket_path(std::filesystem::path const& base_directory) {
  std::filesystem::path const probe = base_directory / SOCKET_DIR_PREFIX / SOCKET_FILENAME;
  return probe.string().size() < sizeof(sockaddr_un{}.sun_path);
}

std::filesystem::path choose_socket_base_directory(
    std::optional<std::filesystem::path> const& explicit_directory) {
  if (explicit_directory.has_value() && fits_unix_socket_path(*explicit_directory)) {
    return *explicit_directory;
  }
  if (char const* const runtime_dir = std::getenv("XDG_RUNTIME_DIR");
      runtime_dir != nullptr && runtime_dir[0] != '\0') {
    std::filesystem::path candidate(runtime_dir);
    if (fits_unix_socket_path(candidate)) {
      return candidate;
    }
  }
  std::error_code error;
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path(error);
  if (error == std::error_code{} && fits_unix_socket_path(temp_dir)) {
    return temp_dir;
  }
  return {"/tmp"};
}

std::string serialize_envelope_line(ipc_wire::IpcEnvelope const& envelope) {
  std::string json;
  google::protobuf::json::PrintOptions options;
  options.always_print_fields_with_no_presence = false;
  if (!google::protobuf::json::MessageToJsonString(envelope, &json, options).ok()) {
    return "{}\n";
  }
  json.push_back('\n');
  return json;
}

bool parse_envelope(std::string_view const line, ipc_wire::IpcEnvelope& out) {
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  return google::protobuf::json::JsonStringToMessage(line, &out, options).ok();
}

}  // namespace

std::unique_ptr<WorkspaceIpcChannel> WorkspaceIpcChannel::start(
    std::optional<std::filesystem::path> const& socket_directory) {
  std::filesystem::path const base_directory = choose_socket_base_directory(socket_directory);
  std::filesystem::create_directories(base_directory);
  std::string dir_template = (base_directory / SOCKET_DIR_PREFIX).string();
  if (::mkdtemp(dir_template.data()) == nullptr) {
    throw_errno("create workspace ipc socket directory");
  }
  std::filesystem::path const owned_dir(dir_template);
  if (::chmod(owned_dir.c_str(), SOCKET_DIR_MODE) != 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved, std::generic_category(), "chmod workspace ipc directory");
  }

  std::filesystem::path const sock_path = owned_dir / SOCKET_FILENAME;
  sockaddr_un address{};
  if (sock_path.string().size() >= sizeof(address.sun_path)) {
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::runtime_error("workspace ipc socket path too long: " + sock_path.string());
  }

  int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved, std::generic_category(), "create workspace ipc socket");
  }
  base::OwnedFileDescriptor listener{base::FileDescriptor(fd)};

  address.sun_family = AF_UNIX;
  std::strncpy(address.sun_path, sock_path.c_str(), sizeof(address.sun_path) - 1U);
  if (::bind(listener.get().value(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved, std::generic_category(), "bind workspace ipc socket");
  }
  if (::chmod(sock_path.c_str(), SOCKET_FILE_MODE) != 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved, std::generic_category(), "chmod workspace ipc socket");
  }
  if (::listen(listener.get().value(), 32) != 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved, std::generic_category(), "listen on workspace ipc socket");
  }

  return std::unique_ptr<WorkspaceIpcChannel>(
      new WorkspaceIpcChannel(std::move(listener), owned_dir, sock_path));
}

WorkspaceIpcChannel::WorkspaceIpcChannel(base::OwnedFileDescriptor listener_descriptor_value,
                                         std::filesystem::path owned_directory_value,
                                         std::filesystem::path socket_path_value)
    : listener_descriptor(std::move(listener_descriptor_value)),
      owned_directory(std::move(owned_directory_value)),
      listener_socket_path(std::move(socket_path_value)) {}

WorkspaceIpcChannel::~WorkspaceIpcChannel() {
  clients.clear();
  listener_descriptor = base::OwnedFileDescriptor{};
  std::error_code remove_error;
  std::filesystem::remove_all(owned_directory, remove_error);
}

std::vector<base::FileDescriptor> WorkspaceIpcChannel::poll_descriptors() const {
  std::vector<base::FileDescriptor> descriptors;
  descriptors.reserve(1U + clients.size());
  if (clients.size() < MAX_CONCURRENT_CLIENTS) {
    descriptors.push_back(listener_descriptor.get());
  }
  for (ClientConnection const& client : clients) {
    descriptors.push_back(client.descriptor.get());
  }
  return descriptors;
}

std::vector<WorkspaceIpcPollEntry> WorkspaceIpcChannel::poll_entries() const {
  std::vector<WorkspaceIpcPollEntry> entries;
  entries.reserve(1U + clients.size());
  if (clients.size() < MAX_CONCURRENT_CLIENTS) {
    entries.push_back(
        WorkspaceIpcPollEntry{.descriptor = listener_descriptor.get(), .want_write = false});
  }
  for (ClientConnection const& client : clients) {
    entries.push_back(WorkspaceIpcPollEntry{.descriptor = client.descriptor.get(),
                                            .want_write = !client.write_buffer.empty()});
  }
  return entries;
}

void WorkspaceIpcChannel::flush_client_write_buffer(ClientConnection& client) {
  int const fd = client.descriptor.get().value();
  while (!client.write_buffer.empty()) {
    ssize_t const written =
        ::send(fd, client.write_buffer.data(), client.write_buffer.size(), MSG_NOSIGNAL);
    if (written > 0) {
      client.write_buffer.erase(0U, static_cast<std::size_t>(written));
      continue;
    }
    if (written < 0 && errno == EINTR) {
      continue;
    }
    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      break;
    }
    client.broken = true;
    client.write_buffer.clear();
    break;
  }
}

bool WorkspaceIpcChannel::queue_client_line(ClientConnection& client, std::string_view const line,
                                            std::size_t const max_write_buffer_bytes) {
  if (client.broken) {
    return false;
  }
  if (line.size() > max_write_buffer_bytes ||
      client.write_buffer.size() > max_write_buffer_bytes - line.size()) {
    return false;
  }
  client.write_buffer.append(line);
  flush_client_write_buffer(client);
  return !client.broken;
}

void WorkspaceIpcChannel::prune_closed_clients() {
  std::erase_if(clients, [](ClientConnection const& client) {
    return client.broken || (client.close_after_write && client.write_buffer.empty());
  });
}

void WorkspaceIpcChannel::flush_writable() {
  for (ClientConnection& client : clients) {
    if (!client.write_buffer.empty()) {
      flush_client_write_buffer(client);
    }
  }
  prune_closed_clients();
}

void WorkspaceIpcChannel::accept_pending_clients() {
  while (clients.size() < MAX_CONCURRENT_CLIENTS) {
    int const client_fd = ::accept4(listener_descriptor.get().value(), nullptr, nullptr,
                                    SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (client_fd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        break;
      }
      break;
    }
    clients.push_back(ClientConnection{
        .descriptor = base::OwnedFileDescriptor(base::FileDescriptor(client_fd)),
        .read_buffer = {},
        .write_buffer = {},
        .close_after_write = false,
        .broken = false,
        .is_editor = false,
        .editor_kind = {},
        .tray_key = {},
        .pane_id = std::nullopt,
        .pid = 0,
    });
  }
}

void WorkspaceIpcChannel::process_readable(WorkspaceIpcCallbacks const& callbacks) {
  accept_pending_clients();

  std::array<char, 8192> chunk{};
  std::vector<ClientConnection> remaining;
  remaining.reserve(clients.size());

  std::vector<EditorPaneIdentity> newly_registered_editors;

  for (ClientConnection& client : clients) {
    if (!client.write_buffer.empty()) {
      flush_client_write_buffer(client);
    }
    if (client.broken || (client.close_after_write && client.write_buffer.empty())) {
      continue;
    }

    bool keep = true;
    if (!client.close_after_write) {
      while (true) {
        ssize_t const count = ::read(client.descriptor.get().value(), chunk.data(), chunk.size());
        if (count > 0) {
          client.read_buffer.append(chunk.data(), static_cast<std::size_t>(count));
          if (client.read_buffer.size() > MAX_CLIENT_BUFFER_BYTES) {
            keep = false;
            break;
          }
          continue;
        }
        if (count == 0) {
          keep = false;
          break;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
          break;
        }
        if (errno == EINTR) {
          continue;
        }
        keep = false;
        break;
      }
    }

    std::size_t newline = client.read_buffer.find('\n');
    while (newline != std::string::npos && !client.close_after_write && !client.broken) {
      std::string const line = client.read_buffer.substr(0U, newline);
      client.read_buffer.erase(0U, newline + 1U);
      newline = client.read_buffer.find('\n');
      if (line.empty()) {
        continue;
      }
      ipc_wire::IpcEnvelope msg;
      if (!parse_envelope(line, msg)) {
        continue;
      }
      std::string_view const op = msg.op();
      if (op == "clipboard_copy") {
        std::optional<EditorPaneIdentity> sender;
        if (std::optional<PaneId> const pane = client.pane_id;
            client.is_editor && pane.has_value()) {
          sender = EditorPaneIdentity{.tray_key = client.tray_key, .pane_id = *pane};
        }
        bool const ok = callbacks.on_clipboard_copy &&
                        callbacks.on_clipboard_copy(msg.text(), msg.source(), sender);
        if (!client.is_editor || msg.req_id() > 0U) {
          ipc_wire::IpcEnvelope reply;
          reply.set_op("reply");
          reply.set_req_id(msg.req_id());
          reply.set_ok(ok);
          static_cast<void>(queue_client_line(
              client, serialize_envelope_line(reply),
              client.is_editor ? MAX_EDITOR_PUSH_QUEUE_BYTES : MAX_ONE_SHOT_REPLY_QUEUE_BYTES));
        }
        if (!client.is_editor) {
          client.close_after_write = true;
          break;
        }
        continue;
      }
      if (op == "clipboard_paste") {
        std::optional<std::string> const text =
            callbacks.on_clipboard_paste ? callbacks.on_clipboard_paste() : std::nullopt;
        ipc_wire::IpcEnvelope reply;
        reply.set_op("reply");
        reply.set_req_id(msg.req_id());
        reply.set_ok(text.has_value());
        if (text.has_value()) {
          reply.set_text(*text);
        }
        static_cast<void>(queue_client_line(client, serialize_envelope_line(reply),
                                            MAX_ONE_SHOT_REPLY_QUEUE_BYTES));
        if (!client.is_editor) {
          client.close_after_write = true;
          break;
        }
        continue;
      }
      if (op == "register_editor") {
        std::optional<PaneId> const pane = PaneId::from_value(msg.pane_id());
        if (pane.has_value() && !msg.tray_key().empty()) {
          client.is_editor = true;
          client.editor_kind = msg.editor().empty() ? "nvim" : msg.editor();
          client.tray_key = msg.tray_key();
          client.pane_id = *pane;
          client.pid = msg.pid();
          newly_registered_editors.push_back(
              EditorPaneIdentity{.tray_key = client.tray_key, .pane_id = *pane});
        }
        continue;
      }
      if (op == "register_cli_agent") {
        std::optional<std::string> launch_id;
        if (std::optional<PaneId> const pane = PaneId::from_value(msg.pane_id());
            pane.has_value() && !msg.tray_key().empty() && callbacks.on_register_cli_agent) {
          launch_id = callbacks.on_register_cli_agent(CliAgentRegistrationRequest{
              .provider = msg.source(),
              .tray_key = msg.tray_key(),
              .pane_id = *pane,
          });
        }
        ipc_wire::IpcEnvelope reply;
        reply.set_op("reply");
        reply.set_req_id(msg.req_id());
        reply.set_ok(launch_id.has_value());
        if (launch_id.has_value()) {
          reply.set_text(*launch_id);
        }
        static_cast<void>(queue_client_line(client, serialize_envelope_line(reply),
                                            MAX_ONE_SHOT_REPLY_QUEUE_BYTES));
        if (!client.is_editor) {
          client.close_after_write = true;
          break;
        }
        continue;
      }
      if (op == "ledger_list" || op == "ledger_add" || op == "ledger_update" ||
          op == "ledger_delete" || op == "list_workspace" || op == "spawn_agent" ||
          op == "set_repository_nickname" || op == "review_reply") {
        IpcJsonResult result{.ok = false, .json = {}, .error = "Operation not supported"};
        if (op == "ledger_list" && callbacks.on_ledger_list) {
          LedgerListIpcRequest req;
          if (msg.has_status() && !msg.status().empty()) {
            req.status = msg.status();
          }
          if (msg.has_repository_root() && !msg.repository_root().empty()) {
            req.repository_root = msg.repository_root();
          }
          result = callbacks.on_ledger_list(req);
        } else if (op == "ledger_add" && callbacks.on_ledger_add) {
          LedgerAddIpcRequest req{
              .title = msg.has_title() ? msg.title() : std::string{},
              .details = msg.has_details() ? msg.details() : std::string{},
              .repository_root = msg.has_repository_root() ? msg.repository_root() : std::string{},
              .suggested_branch = msg.has_branch() ? msg.branch() : std::string{},
              .tags = {},
              .created_by = msg.source(),
              .priority_scores = {},
          };
          req.tags.reserve(static_cast<std::size_t>(msg.tags_size()));
          for (std::string const& tag : msg.tags()) {
            req.tags.push_back(tag);
          }
          req.priority_scores.reserve(static_cast<std::size_t>(msg.priority_scores_size()));
          for (ipc_wire::IpcPriorityScore const& entry : msg.priority_scores()) {
            req.priority_scores.push_back(LedgerPriorityScoreIpcEntry{
                .scorer = entry.scorer(),
                .score = entry.score(),
            });
          }
          result = callbacks.on_ledger_add(req);
        } else if (op == "ledger_update" && callbacks.on_ledger_update) {
          LedgerUpdateIpcRequest req{
              .item_id = msg.item_id(),
              .set_priority_scores = {},
              .clear_priority_scores = {},
          };
          if (msg.has_title()) {
            req.title = msg.title();
          }
          if (msg.has_details()) {
            req.details = msg.details();
          }
          if (msg.has_repository_root()) {
            req.repository_root = msg.repository_root();
          }
          if (msg.has_branch()) {
            req.suggested_branch = msg.branch();
          }
          if (msg.replace_tags()) {
            std::vector<std::string> tags;
            tags.reserve(static_cast<std::size_t>(msg.tags_size()));
            for (std::string const& tag : msg.tags()) {
              tags.push_back(tag);
            }
            req.tags = std::move(tags);
          }
          if (msg.has_status()) {
            req.status = msg.status();
          }
          req.set_priority_scores.reserve(static_cast<std::size_t>(msg.priority_scores_size()));
          for (ipc_wire::IpcPriorityScore const& entry : msg.priority_scores()) {
            req.set_priority_scores.push_back(LedgerPriorityScoreIpcEntry{
                .scorer = entry.scorer(),
                .score = entry.score(),
            });
          }
          req.clear_priority_scores.reserve(static_cast<std::size_t>(msg.clear_scorers_size()));
          for (std::string const& scorer : msg.clear_scorers()) {
            req.clear_priority_scores.push_back(scorer);
          }
          result = callbacks.on_ledger_update(req);
        } else if (op == "ledger_delete" && callbacks.on_ledger_delete) {
          result = callbacks.on_ledger_delete(msg.item_id());
        } else if (op == "list_workspace" && callbacks.on_list_workspace) {
          result = callbacks.on_list_workspace();
        } else if (op == "spawn_agent" && callbacks.on_spawn_agent) {
          SpawnAgentIpcRequest req{
              .repository_root = msg.has_repository_root() ? msg.repository_root() : std::string{},
              .branch = msg.has_branch() ? msg.branch() : std::string{},
              .target_tray_key = msg.target_tray_key(),
              .provider = msg.provider(),
              .dispatch_mode = msg.dispatch_mode(),
              .prompt = msg.prompt(),
              .ledger_item_id = msg.item_id(),
              .focus = msg.focus(),
              .caller_provider = msg.source(),
              .caller_tray_key = msg.tray_key(),
              .caller_pane_id = PaneId::from_value(msg.pane_id()),
              .caller_spawn_depth = msg.spawn_depth(),
          };
          result = callbacks.on_spawn_agent(req);
        } else if (op == "set_repository_nickname" && callbacks.on_set_repository_nickname) {
          RepositoryNicknameIpcRequest req{
              .repository_root = msg.has_repository_root() ? msg.repository_root() : std::string{},
              .nickname = msg.has_nickname() ? msg.nickname() : std::string{},
          };
          result = callbacks.on_set_repository_nickname(req);
        } else if (op == "review_reply" && callbacks.on_review_reply) {
          if (!msg.has_review_reply()) {
            result =
                IpcJsonResult{.ok = false, .json = {}, .error = "review_reply payload missing"};
          } else {
            ipc_wire::IpcReviewReply const& wire = msg.review_reply();
            std::string kind_str;
            switch (wire.kind()) {
              case ipc_wire::IpcReviewReply::KIND_FIXED:
                kind_str = "fixed";
                break;
              case ipc_wire::IpcReviewReply::KIND_REBUTTAL:
                kind_str = "rebuttal";
                break;
              case ipc_wire::IpcReviewReply::KIND_NEED_USER:
                kind_str = "need_user";
                break;
              default:
                break;
            }
            if (wire.session_id().empty() || wire.checkpoint_id().empty() ||
                wire.pass_number() == 0U || kind_str.empty() || wire.summary().empty()) {
              result = IpcJsonResult{
                  .ok = false,
                  .json = {},
                  .error =
                      "review_reply requires non-empty session_id, checkpoint_id, "
                      "pass_number >= 1, valid kind, and summary",
              };
            } else {
              ReviewReplyIpcRequest req{
                  .session_id = wire.session_id(),
                  .checkpoint_id = wire.checkpoint_id(),
                  .pass_number = wire.pass_number(),
                  .kind = std::move(kind_str),
                  .summary = wire.summary(),
                  .finding_stances = {},
                  .refs = {},
                  .tests_run = {},
                  .caller_tray_key = msg.tray_key(),
                  .caller_pane_id = PaneId::from_value(msg.pane_id()),
              };
              bool stance_valid = true;
              std::vector<std::pair<std::string, std::uint32_t>> seen_keys;
              for (ipc_wire::IpcReviewFindingStance const& st : wire.finding_stances()) {
                std::string stance_str;
                if (st.stance() == ipc_wire::IpcReviewFindingStance::STANCE_SUPPORT) {
                  stance_str = "support";
                } else if (st.stance() == ipc_wire::IpcReviewFindingStance::STANCE_DISSENT) {
                  stance_str = "dissent";
                }
                if (st.finding_id().empty() || st.resolution_revision() == 0U ||
                    stance_str.empty()) {
                  result = IpcJsonResult{
                      .ok = false,
                      .json = {},
                      .error =
                          "review_reply finding_stances require finding_id, "
                          "resolution_revision >= 1, and support|dissent stance",
                  };
                  stance_valid = false;
                  break;
                }
                std::pair<std::string, std::uint32_t> const key{st.finding_id(),
                                                                st.resolution_revision()};
                if (std::ranges::find(seen_keys, key) != seen_keys.end()) {
                  result = IpcJsonResult{
                      .ok = false,
                      .json = {},
                      .error = "review_reply contains duplicate (finding_id, resolution_revision)",
                  };
                  stance_valid = false;
                  break;
                }
                seen_keys.push_back(key);
                req.finding_stances.push_back(ReviewFindingStanceIpcEntry{
                    .finding_id = st.finding_id(),
                    .resolution_revision = st.resolution_revision(),
                    .stance = std::move(stance_str),
                    .rationale = st.rationale(),
                });
              }
              if (stance_valid) {
                for (std::string const& ref : wire.refs()) {
                  req.refs.push_back(ref);
                }
                for (std::string const& test_entry : wire.tests_run()) {
                  req.tests_run.push_back(test_entry);
                }
                result = callbacks.on_review_reply(req);
              }
            }
          }
        }
        ipc_wire::IpcEnvelope reply;
        reply.set_op("reply");
        reply.set_req_id(msg.req_id());
        reply.set_ok(result.ok);
        if (!result.json.empty()) {
          reply.set_text(result.json);
        }
        if (!result.error.empty()) {
          reply.set_error(result.error);
        }
        static_cast<void>(queue_client_line(client, serialize_envelope_line(reply),
                                            MAX_ONE_SHOT_REPLY_QUEUE_BYTES));
        if (!client.is_editor) {
          client.close_after_write = true;
          break;
        }
        continue;
      }
    }

    if (client.broken) {
      keep = false;
    } else if (client.close_after_write) {
      keep = !client.write_buffer.empty();
    }

    if (keep) {
      remaining.push_back(std::move(client));
    }
  }

  clients = std::move(remaining);

  if (callbacks.on_editor_registered) {
    for (EditorPaneIdentity const& editor : newly_registered_editors) {
      callbacks.on_editor_registered(editor);
    }
  }
}

WorkspaceIpcChannel::ClientConnection* WorkspaceIpcChannel::find_editor_connection(
    std::string_view const tray_key, PaneId const pane_id) {
  // Search newest-first so the innermost/latest editor on the pane wins.
  for (ClientConnection& client : std::ranges::reverse_view(clients)) {
    if (!client.broken && client.is_editor && client.tray_key == tray_key &&
        client.pane_id == pane_id) {
      return &client;
    }
  }
  return nullptr;
}

WorkspaceIpcChannel::ClientConnection const* WorkspaceIpcChannel::find_editor_connection(
    std::string_view const tray_key, PaneId const pane_id) const {
  for (ClientConnection const& client : std::ranges::reverse_view(clients)) {
    if (!client.broken && client.is_editor && client.tray_key == tray_key &&
        client.pane_id == pane_id) {
      return &client;
    }
  }
  return nullptr;
}

bool WorkspaceIpcChannel::has_editor_in_pane(std::string_view const tray_key,
                                             PaneId const pane_id) const {
  return find_editor_connection(tray_key, pane_id) != nullptr;
}

std::optional<PaneId> WorkspaceIpcChannel::find_editor_pane_in_tray(
    std::string_view const tray_key) const {
  std::vector<PaneId> const panes = editor_panes_in_tray(tray_key);
  if (panes.empty()) {
    return std::nullopt;
  }
  return panes.front();
}

std::vector<PaneId> WorkspaceIpcChannel::editor_panes_in_tray(
    std::string_view const tray_key) const {
  std::vector<PaneId> result;
  for (ClientConnection const& client : std::ranges::reverse_view(clients)) {
    if (std::optional<PaneId> const pane = client.pane_id;
        !client.broken && client.is_editor && client.tray_key == tray_key && pane.has_value()) {
      if (std::ranges::find(result, *pane) == result.end()) {
        result.push_back(*pane);
      }
    }
  }
  return result;
}

std::optional<std::string> WorkspaceIpcChannel::send_editor_rpc(ClientConnection& client,
                                                                EditorRpcRequest const request) {
  int const fd = client.descriptor.get().value();
  auto const deadline = std::chrono::steady_clock::now() + request.timeout;

  auto flush_until_deadline = [&]() -> bool {
    while (!client.write_buffer.empty()) {
      flush_client_write_buffer(client);
      if (client.broken) {
        return false;
      }
      if (client.write_buffer.empty()) {
        return true;
      }
      auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
          deadline - std::chrono::steady_clock::now());
      if (remaining.count() <= 0) {
        return false;
      }
      pollfd pfd{.fd = fd, .events = POLLOUT, .revents = 0};
      int const ready = ::poll(&pfd, 1, static_cast<int>(remaining.count()));
      if (ready < 0) {
        if (errno == EINTR) {
          continue;
        }
        client.broken = true;
        client.write_buffer.clear();
        return false;
      }
      if (ready == 0) {
        return false;
      }
    }
    return !client.broken;
  };

  // Finish flushing any queued async frames before queuing this RPC so line boundaries stay
  // intact and an unresponsive editor never receives a delayed stale RPC later.
  if (!flush_until_deadline()) {
    return std::nullopt;
  }
  if (!queue_client_line(client, request.request_line, MAX_ONE_SHOT_REPLY_QUEUE_BYTES)) {
    return std::nullopt;
  }
  if (!flush_until_deadline()) {
    // Request line started transmitting but could not finish before deadline: drop the connection
    // so the partial line cannot corrupt subsequent JSON-lines framing.
    client.broken = true;
    client.write_buffer.clear();
    return std::nullopt;
  }

  std::array<char, 4096> chunk{};
  std::string deferred_lines;
  auto restore_deferred = [&]() {
    if (!deferred_lines.empty()) {
      client.read_buffer.insert(0U, deferred_lines);
    }
  };
  while (true) {
    std::size_t newline = client.read_buffer.find('\n');
    while (newline != std::string::npos) {
      std::string line = client.read_buffer.substr(0U, newline);
      client.read_buffer.erase(0U, newline + 1U);
      newline = client.read_buffer.find('\n');
      ipc_wire::IpcEnvelope reply;
      if (parse_envelope(line, reply) && reply.req_id() == request.req_id) {
        restore_deferred();
        return line;
      }
      if (!line.empty()) {
        deferred_lines.append(line);
        deferred_lines.push_back('\n');
      }
    }

    auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (remaining.count() <= 0) {
      restore_deferred();
      return std::nullopt;
    }
    pollfd pfd{.fd = fd, .events = POLLIN, .revents = 0};
    int const ready = ::poll(&pfd, 1, static_cast<int>(remaining.count()));
    if (ready <= 0) {
      if (ready < 0 && errno == EINTR) {
        continue;
      }
      restore_deferred();
      return std::nullopt;
    }
    ssize_t const count = ::read(fd, chunk.data(), chunk.size());
    if (count > 0) {
      client.read_buffer.append(chunk.data(), static_cast<std::size_t>(count));
      if (client.read_buffer.size() > MAX_CLIENT_BUFFER_BYTES) {
        client.broken = true;
        restore_deferred();
        return std::nullopt;
      }
    } else if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      client.broken = true;
      restore_deferred();
      return std::nullopt;
    }
  }
}

std::optional<EditorVisualSelection> WorkspaceIpcChannel::request_visual_selection(
    std::string_view const tray_key, PaneId const pane_id, int const timeout_ms) {
  ClientConnection* const client = find_editor_connection(tray_key, pane_id);
  if (client == nullptr) {
    return std::nullopt;
  }
  std::uint64_t const req_id = next_request_id++;
  ipc_wire::IpcEnvelope req;
  req.set_op("get_visual_selection");
  req.set_req_id(req_id);
  std::string const request_line = serialize_envelope_line(req);
  std::optional<std::string> const raw =
      send_editor_rpc(*client, EditorRpcRequest{.request_line = request_line,
                                                .req_id = req_id,
                                                .timeout = std::chrono::milliseconds(timeout_ms)});
  prune_closed_clients();
  if (!raw.has_value()) {
    return std::nullopt;
  }
  ipc_wire::IpcEnvelope reply;
  if (!parse_envelope(*raw, reply) || !reply.active() || reply.text().empty()) {
    return std::nullopt;
  }
  return EditorVisualSelection{
      .text = reply.text(),
      .file = reply.file(),
      .start_line = reply.start_line(),
      .end_line = reply.end_line(),
      .filetype = reply.filetype(),
  };
}

EditorOpenTabResult WorkspaceIpcChannel::request_open_tab(std::string_view const tray_key,
                                                          PaneId const pane_id,
                                                          std::string_view const abs_path,
                                                          std::optional<int> const line,
                                                          int const timeout_ms) {
  ClientConnection* const client = find_editor_connection(tray_key, pane_id);
  if (client == nullptr) {
    return {.ok = false, .error = "No connected editor in pane", .timed_out = false};
  }
  std::uint64_t const req_id = next_request_id++;
  ipc_wire::IpcEnvelope req;
  req.set_op("open_tab");
  req.set_req_id(req_id);
  req.set_path(std::string(abs_path));
  if (line.has_value() && *line > 0) {
    req.set_line(*line);
  }
  std::string const request_line = serialize_envelope_line(req);
  std::optional<std::string> const raw =
      send_editor_rpc(*client, EditorRpcRequest{.request_line = request_line,
                                                .req_id = req_id,
                                                .timeout = std::chrono::milliseconds(timeout_ms)});
  prune_closed_clients();
  if (!raw.has_value()) {
    return {.ok = false, .error = "Editor did not respond in time", .timed_out = true};
  }
  ipc_wire::IpcEnvelope reply;
  if (!parse_envelope(*raw, reply)) {
    return {.ok = false, .error = "Invalid editor reply", .timed_out = false};
  }
  return {.ok = reply.ok(), .error = reply.error(), .timed_out = false};
}

void WorkspaceIpcChannel::broadcast_clipboard_update(
    std::string_view const text, std::optional<EditorPaneIdentity> const& exclude_sender) {
  if (text.empty() || text.size() > MAX_EDITOR_CLIPBOARD_PUSH_BYTES) {
    return;
  }
  ipc_wire::IpcEnvelope msg;
  msg.set_op("clipboard_updated");
  msg.set_text(std::string(text));
  std::string const line = serialize_envelope_line(msg);
  for (ClientConnection& client : clients) {
    std::optional<PaneId> const pane = client.pane_id;
    if (!client.is_editor || !pane.has_value()) {
      continue;
    }
    if (exclude_sender.has_value() && client.tray_key == exclude_sender->tray_key &&
        *pane == exclude_sender->pane_id) {
      continue;
    }
    static_cast<void>(queue_client_line(client, line, MAX_EDITOR_PUSH_QUEUE_BYTES));
  }
  prune_closed_clients();
}

void WorkspaceIpcChannel::send_clipboard_update(EditorPaneIdentity const& target,
                                                std::string_view const text) {
  if (text.empty() || text.size() > MAX_EDITOR_CLIPBOARD_PUSH_BYTES) {
    return;
  }
  ClientConnection* const client = find_editor_connection(target.tray_key, target.pane_id);
  if (client == nullptr) {
    return;
  }
  ipc_wire::IpcEnvelope msg;
  msg.set_op("clipboard_updated");
  msg.set_text(std::string(text));
  std::string const line = serialize_envelope_line(msg);
  static_cast<void>(queue_client_line(*client, line, MAX_EDITOR_PUSH_QUEUE_BYTES));
  prune_closed_clients();
}

}  // namespace moe::parent
