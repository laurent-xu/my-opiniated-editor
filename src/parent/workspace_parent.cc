#include "src/parent/workspace_parent.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/base/file_descriptor.h"
#include "src/base/process_id.h"
#include "src/parent/agent/agent_provider_event_channel.h"
#include "src/parent/agent/agent_provider_event_forwarder.h"
#include "src/parent/agent/agent_provider_event_router.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_overlay.h"
#include "src/parent/agent/agent_session_picker_model.h"
#include "src/parent/agent/agent_session_registry_store.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/agent/osc_program_status_parser.h"
#include "src/parent/agent/provider_event_wire.pb.h"
#include "src/parent/clipboard/clipboard_manager.h"
#include "src/parent/clipboard/clipboard_overlay.h"
#include "src/parent/clipboard/clipboard_store.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/clipboard/clipboard_wire.pb.h"
#include "src/parent/input/command/parent_input_command.h"
#include "src/parent/input/event/parent_input_event.h"
#include "src/parent/input/parent_input_decoder.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/ipc/workspace_ipc_client.h"
#include "src/parent/overlay/path_picker_overlay.h"
#include "src/parent/pane/pane_geometry.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/runtime/parent_command_dispatcher_config.h"
#include "src/parent/runtime/raw_terminal_mode_guard.h"
#include "src/parent/search/file_search_runner.h"
#include "src/parent/search/file_search_wire.pb.h"
#include "src/parent/shell/shell_configuration.h"
#include "src/parent/status/parent_status.h"
#include "src/parent/status/parent_status_serializer.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/registration/worktree_repository_registrar.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/parent/worktree/worktree_helper_commands.h"

namespace moe::parent {

using base::TerminalSize;

namespace {

constexpr TerminalSize DEFAULT_TERMINAL_SIZE{.rows = 24, .cols = 80};
constexpr int POLL_TIMEOUT_MILLISECONDS = 50;
constexpr std::int64_t MAINTENANCE_INTERVAL_MS = 60000;
constexpr std::chrono::milliseconds ARCHIVE_STOP_GRACE_PERIOD{2500};
constexpr char const* PARENT_STATUS_DESCRIPTOR_ENVIRONMENT = "MOE_PARENT_STATUS_FD";
constexpr char const* PARENT_VIEW_DESCRIPTOR_ENVIRONMENT = "MOE_PARENT_VIEW_FD";
constexpr base::FileDescriptor PARENT_INPUT_DESCRIPTOR{STDIN_FILENO};
constexpr base::FileDescriptor PARENT_OUTPUT_DESCRIPTOR{STDOUT_FILENO};
constexpr std::string_view CLEAR_TERMINAL_SURFACE =
    "\x1b[?1049l\x1b[?1l\x1b[?5l\x1b[?6l\x1b[?7h\x1b[?25h"
    "\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1004l\x1b[?1006l\x1b[?2004l\x1b[?2026l"
    "\x1b[r\x1b[0m\x1b[H\x1b[2J\x1b[3J";

std::sig_atomic_t volatile stop_requested = 0;

struct PendingProcessKill {
  std::string tray_key;
  PaneId pane_id;
  base::ProcessId process_group;
  std::chrono::steady_clock::time_point escalate_at;
};

struct FileSearchContext {
  AsyncFileSearchRunner runner;
  bool open = false;
  std::optional<std::filesystem::path> folder_override;
  std::string file_query;
  bool file_regex = false;
  std::string content_query;
  bool content_regex = false;
  bool searching = false;
  std::uint64_t next_search_id = 1U;
  std::uint64_t latest_search_id = 0U;
  std::string last_tray_key;
  std::optional<FileSearchResponse> last_response;
  std::optional<std::string> error;
  std::optional<std::string> notice;
};

struct ClipboardContext {
  ClipboardManager manager;
  std::unique_ptr<ClipboardOverlay> overlay;
  std::unique_ptr<WorkspaceIpcChannel> ipc;
  FileSearchContext file_search;
  std::filesystem::path parent_executable;
  std::string fzf_executable;
};

struct QuotedPromptContext {
  std::string text;
  std::string source_label;
  std::string language;
};

struct PendingTrayAgentLaunch {
  AgentProvider provider;
  std::optional<QuotedPromptContext> quoted;
};

struct PendingDelayedWrite {
  std::string tray_key;
  PaneId pane_id;
  std::string bytes;
  std::chrono::steady_clock::time_point send_at;
};

struct PendingPanePaste {
  std::string tray_key;
  PaneId pane_id;
  std::string payload;
  std::size_t offset = 0U;
  bool submit_enter_after = false;
};

struct AgentContext {
  std::unique_ptr<AgentProviderEventChannel> event_channel;
  AgentSessionRuntime runtime;
  std::unique_ptr<AgentSessionOverlay> overlay;
  std::string fzf_executable;
  bool browser_document_visible = false;
  std::string visible_tray_key;
  std::vector<PaneId> visible_panes;
  std::map<std::pair<std::string, PaneId>, OscProgramStatusParser> pane_status_parsers;
  std::vector<PendingProcessKill> pending_kills;
  std::vector<PendingDelayedWrite> pending_delayed_writes;
  std::vector<PendingPanePaste> pending_pane_pastes;
  AgentSessionTimestamp last_maintenance_at;
  std::optional<PendingTrayAgentLaunch> pending_tray_launch;
  std::optional<QuotedPromptContext> pending_existing_session_quote;
  std::chrono::steady_clock::time_point last_preview_redraw_at;
  bool preview_redraw_dirty = false;
};

std::string shell_quote_single(std::string_view const value) {
  std::string quoted("'");
  for (char const c : value) {
    if (c == '\'') {
      quoted.append("'\\''");
    } else {
      quoted.push_back(c);
    }
  }
  quoted.push_back('\'');
  return quoted;
}

std::string clipboard_preview_command(ClipboardContext const& clipboard) {
  return shell_quote_single(clipboard.parent_executable.string()) + " --clipboard-preview " +
         shell_quote_single(clipboard.manager.store_directory().string()) + " {1}";
}

bool has_value(char const* value) { return value != nullptr && value[0] != '\0'; }

std::optional<base::FileDescriptor> inherited_descriptor_from_environment(
    char const* const environment) {
  char const* const value = std::getenv(environment);
  if (!has_value(value)) {
    return std::nullopt;
  }

  int descriptor_value = -1;
  char const* const end = value + std::strlen(value);
  std::from_chars_result const result = std::from_chars(value, end, descriptor_value);
  if (result.ec != std::errc{} || result.ptr != end || descriptor_value < 0) {
    throw std::runtime_error(std::string("invalid ") + environment);
  }
  int const descriptor_flags = fcntl(descriptor_value, F_GETFD);
  if (descriptor_flags < 0 ||
      fcntl(descriptor_value, F_SETFD, descriptor_flags | FD_CLOEXEC) != 0) {
    throw std::runtime_error(std::string("failed to protect ") + environment + ": " +
                             std::strerror(errno));
  }
  if (unsetenv(environment) != 0) {
    throw std::runtime_error(std::string("failed to clear ") + environment + ": " +
                             std::strerror(errno));
  }
  return base::FileDescriptor(descriptor_value);
}

void handle_stop_signal(int const signal_number) {
  static_cast<void>(signal_number);
  stop_requested = 1;
}

bool configure_terminal_environment() {
  std::string const terminal_type(terminal_type_for_child(std::getenv("TERM")));
  if (setenv("TERM", terminal_type.c_str(), 1) != 0) {
    std::cerr << "workspace_parent: failed to set TERM: " << std::strerror(errno) << '\n';
    return false;
  }
  return true;
}

TerminalSize sanitized_terminal_size(winsize const window_size) {
  if (window_size.ws_row == 0 || window_size.ws_col == 0) {
    return DEFAULT_TERMINAL_SIZE;
  }
  return {.rows = static_cast<int>(window_size.ws_row),
          .cols = static_cast<int>(window_size.ws_col)};
}

TerminalSize terminal_size_from(base::FileDescriptor const terminal) {
  winsize window_size{};
  if (terminal.is_valid() && ioctl(terminal.value(), TIOCGWINSZ, &window_size) == 0) {
    return sanitized_terminal_size(window_size);
  }
  return DEFAULT_TERMINAL_SIZE;
}

bool same_size(TerminalSize const left, TerminalSize const right) {
  return left.rows == right.rows && left.cols == right.cols;
}

pollfd readable_descriptor(base::FileDescriptor const descriptor) {
  return {.fd = descriptor.value(), .events = POLLIN, .revents = 0};
}

void write_all(base::FileDescriptor const output, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(output.value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw std::runtime_error(std::string("write failed: ") + std::strerror(errno));
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

ParentOverlayKind active_overlay_kind(TrayManager const& trays, AgentContext const& agent,
                                      ClipboardContext const& clipboard) {
  if (clipboard.overlay != nullptr) {
    return ParentOverlayKind::CLIPBOARD_PICKER;
  }
  if (agent.overlay != nullptr) {
    return ParentOverlayKind::AGENT_PICKER;
  }
  if (trays.active_worktree_management_overlay() != nullptr) {
    return ParentOverlayKind::WORKTREE_MANAGEMENT;
  }
  return ParentOverlayKind::NONE;
}

ParentPaneMode active_pane_mode(TrayManager const& trays) {
  std::optional<PaneMoveSession> const& move = trays.active_pane_move_session();
  if (move.has_value()) {
    if (move->operation() == PaneMoveOperation::SWAP) {
      return ParentPaneMode::SWAP_TARGET;
    }
    return move->stage() == PaneMoveStage::TARGET ? ParentPaneMode::MOVE_TARGET
                                                  : ParentPaneMode::MOVE_DROP;
  }
  return trays.active_pane_selection().has_value() ? ParentPaneMode::SELECTION
                                                   : ParentPaneMode::NONE;
}

std::size_t active_pane_selected_nodes(TrayManager const& trays) {
  std::optional<PaneMoveSession> const& move = trays.active_pane_move_session();
  if (move.has_value()) {
    return move->source().nodes().size();
  }
  std::optional<PaneSelection> const& selection = trays.active_pane_selection();
  return selection.has_value() ? selection->nodes().size() : 0U;
}

std::optional<WorktreeOverlayControls> worktree_controls(
    TrayManager const& trays, WorktreeManagementOverlay const* const overlay) {
  if (overlay == nullptr) {
    return std::nullopt;
  }
  std::optional<TrayId> const target = overlay->highlighted_tray_id();
  return WorktreeOverlayControls{
      .can_clear = target.has_value() && trays.has_tray(*target),
      .can_remove = target.has_value() && target->kind() == TrayIdKind::WORKTREE,
      .confirming = overlay->has_tray_action_confirmation(),
      .editing = overlay->is_editing(),
      .running = overlay->is_running(),
  };
}

AgentQueueStatus build_agent_queue_status(AgentContext const& agent) {
  AgentSessionTimestamp const now = current_agent_timestamp();
  AgentQueueStatus status{
      .side_pane_open = agent.runtime.side_pane_open(),
      .counts = agent.runtime.attention_counts(),
      .archived_count = agent.runtime.ordered_archived_sessions().size(),
      .notice = agent.runtime.status_notice(),
      .pending_archive_session_id =
          agent.runtime.pending_archive_confirmation().has_value()
              ? std::optional<std::string>(agent.runtime.pending_archive_confirmation()->value())
              : std::nullopt,
      .picker_view =
          agent.overlay == nullptr
              ? std::nullopt
              : std::optional<std::string>(
                    agent.overlay->view() == AgentPickerView::RECENT ? "recent" : "archive"),
      .picker_mode = (agent.overlay != nullptr && agent.pending_existing_session_quote.has_value())
                         ? std::optional<std::string>("sendQuote")
                         : std::nullopt,
      .sessions = {},
  };

  std::vector<AgentSession const*> const ordered = agent.runtime.ordered_active_sessions();
  status.sessions.reserve(ordered.size());
  for (AgentSession const* const session : ordered) {
    status.sessions.push_back(AgentQueueStatusItem{
        .id = session->id.value(),
        .provider = session->provider,
        .state = session->state,
        .needs_action_reason = session->needs_action_reason,
        .priority_rank = agent.runtime.priority_rank(session->id),
        .tray_key = session->location.tray_key,
        .tray_label = session->location.tray_label,
        .pane_id = session->location.pane_id,
        .age_label = format_agent_relative_age_ms(
            now.milliseconds_since_epoch() - session->last_activity_at.milliseconds_since_epoch()),
        .resumable = session->provider_session_id.has_value(),
        .prompt_snippet = session->prompt_snippet,
    });
  }
  return status;
}

ClipboardStatus build_clipboard_status(ClipboardContext const& clipboard) {
  ClipboardStats const stats = clipboard.manager.stats();
  return ClipboardStatus{
      .short_count = stats.short_count,
      .long_count = stats.long_count,
      .long_total_bytes = stats.long_total_bytes,
      .picker_view =
          clipboard.overlay == nullptr
              ? std::nullopt
              : std::optional<std::string>(clipboard_view_wire_name(clipboard.overlay->view())),
      .notice = clipboard.manager.notice(),
  };
}

void append_json_escaped(std::string& output, std::string_view const value) {
  constexpr std::array<char, 16> HEX = {'0', '1', '2', '3', '4', '5', '6', '7',
                                        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
  output.push_back('"');
  for (unsigned char const byte : value) {
    switch (byte) {
      case '"':
        output.append("\\\"");
        break;
      case '\\':
        output.append("\\\\");
        break;
      case '\b':
        output.append("\\b");
        break;
      case '\f':
        output.append("\\f");
        break;
      case '\n':
        output.append("\\n");
        break;
      case '\r':
        output.append("\\r");
        break;
      case '\t':
        output.append("\\t");
        break;
      default:
        if (byte < 0x20U) {
          output.append("\\u00");
          output.push_back(HEX[byte >> 4U]);
          output.push_back(HEX[byte & 0x0FU]);
        } else {
          output.push_back(static_cast<char>(byte));
        }
        break;
    }
  }
  output.push_back('"');
}

void send_ui_event(std::optional<base::FileDescriptor> const view_descriptor,
                   std::string_view const json_payload) {
  if (!view_descriptor.has_value()) {
    return;
  }
  if (json_payload.size() + 1U > MAX_PANE_VIEW_FRAME_SIZE) {
    std::cerr << "workspace_parent: skipping oversized ui event (" << json_payload.size()
              << " bytes)\n";
    return;
  }
  try {
    write_all(*view_descriptor,
              encode_pane_view_frame(PaneViewUiEvent{.payload = std::string(json_payload)}));
  } catch (std::invalid_argument const& error) {
    std::cerr << "workspace_parent: failed to encode ui event: " << error.what() << '\n';
  }
}

void send_open_prompt_composer_event(std::optional<base::FileDescriptor> const view_descriptor,
                                     AgentProvider const provider, TrayId const& tray_id,
                                     QuotedPromptContext const& quoted) {
  std::string json = R"({"event":"openPromptComposer","mode":"newAgent","provider":)";
  append_json_escaped(json, agent_provider_wire_name(provider));
  json.append(R"(,"trayKey":)");
  append_json_escaped(json, tray_id.key());
  json.append(R"(,"trayLabel":)");
  append_json_escaped(json, tray_id.label());
  json.append(R"(,"text":)");
  append_json_escaped(json, quoted.text);
  json.append(R"(,"sourceLabel":)");
  append_json_escaped(json, quoted.source_label);
  json.append(R"(,"language":)");
  append_json_escaped(json, quoted.language);
  json.push_back('}');
  send_ui_event(view_descriptor, json);
}

void send_open_existing_session_composer_event(
    std::optional<base::FileDescriptor> const view_descriptor, AgentSession const& session,
    QuotedPromptContext const& quoted, bool const resuming = false) {
  std::string json = R"({"event":"openPromptComposer","mode":"existingSession","sessionId":)";
  append_json_escaped(json, session.id.value());
  json.append(R"(,"provider":)");
  append_json_escaped(json, agent_provider_wire_name(session.provider));
  json.append(R"(,"providerLabel":)");
  append_json_escaped(json, agent_provider_display_name(session.provider));
  json.append(R"(,"trayKey":)");
  append_json_escaped(json, session.location.tray_key);
  json.append(R"(,"trayLabel":)");
  append_json_escaped(json, session.location.tray_label);
  json.append(R"(,"paneId":)");
  append_json_escaped(json, std::to_string(session.location.pane_id.value()));
  json.append(R"(,"text":)");
  append_json_escaped(json, quoted.text);
  json.append(R"(,"sourceLabel":)");
  append_json_escaped(json, quoted.source_label);
  json.append(R"(,"language":)");
  append_json_escaped(json, quoted.language);
  json.append(R"(,"resuming":)");
  json.append(resuming ? "true" : "false");
  json.push_back('}');
  send_ui_event(view_descriptor, json);
}

std::filesystem::path effective_file_search_root(TrayManager const& trays,
                                                 FileSearchContext const& fs) {
  if (fs.folder_override.has_value() && !fs.folder_override->empty()) {
    return *fs.folder_override;
  }
  return trays.active_snapshot().working_directory;
}

FileSearchSidePaneStatus build_file_search_status(TrayManager const& trays,
                                                  FileSearchContext const& fs) {
  return FileSearchSidePaneStatus{
      .open = fs.open,
      .folder = effective_file_search_root(trays, fs).string(),
      .folder_overridden = fs.folder_override.has_value(),
      .file_query = fs.file_query,
      .file_regex = fs.file_regex,
      .content_query = fs.content_query,
      .content_regex = fs.content_regex,
      .searching = fs.searching,
      .error = fs.error,
      .notice = fs.notice,
  };
}

void send_file_search_results_event(std::optional<base::FileDescriptor> const view_descriptor,
                                    FileSearchResponse const& resp) {
  std::string json = R"({"event":"fileSearchResults","searchId":)";
  json.append(std::to_string(resp.search_id));
  json.append(R"(,"rootDirectory":)");
  append_json_escaped(json, resp.root_directory);
  json.append(R"(,"totalMatches":)");
  json.append(std::to_string(resp.total_matches));
  json.append(R"(,"truncated":)");
  json.append(resp.truncated ? "true" : "false");
  if (resp.error.has_value()) {
    json.append(R"(,"error":)");
    append_json_escaped(json, *resp.error);
  }
  json.append(R"(,"items":[)");
  for (std::size_t index = 0U; index < resp.items.size(); ++index) {
    if (index > 0U) {
      json.push_back(',');
    }
    FileSearchItem const& item = resp.items[index];
    json.append(R"({"relativePath":)");
    append_json_escaped(json, item.relative_path);
    json.append(R"(,"absolutePath":)");
    append_json_escaped(json, item.absolute_path);
    json.append(R"(,"matchCount":)");
    json.append(std::to_string(item.match_count));
    json.append(R"(,"firstLine":)");
    json.append(std::to_string(item.first_line));
    json.append(R"(,"firstSnippet":)");
    append_json_escaped(json, item.first_snippet);
    json.push_back('}');
  }
  json.append("]}");
  send_ui_event(view_descriptor, json);
}

void trigger_file_search(TrayManager const& trays, FileSearchContext& fs) {
  std::uint64_t const id = fs.next_search_id++;
  fs.latest_search_id = id;
  fs.searching = true;
  fs.error.reset();
  fs.last_tray_key = trays.active_id().key();
  fs.runner.start_search(FileSearchRequest{
      .search_id = id,
      .root_directory = effective_file_search_root(trays, fs),
      .file_query = fs.file_query,
      .file_regex = fs.file_regex,
      .content_query = fs.content_query,
      .content_regex = fs.content_regex,
      .rg_executable = configured_rg_executable(),
  });
}

std::string configured_editor_executable() {
  if (char const* const env = std::getenv("MOE_EDITOR_COMMAND"); env != nullptr && env[0] != '\0') {
    return env;
  }
  if (char const* const path_env = std::getenv("PATH"); path_env != nullptr) {
    std::string_view remaining(path_env);
    while (!remaining.empty()) {
      std::size_t const colon = remaining.find(':');
      std::string_view const dir =
          colon == std::string_view::npos ? remaining : remaining.substr(0U, colon);
      if (!dir.empty()) {
        std::filesystem::path const candidate = std::filesystem::path(dir) / "nvim";
        if (::access(candidate.c_str(), X_OK) == 0) {
          return "nvim";
        }
      }
      if (colon == std::string_view::npos) {
        break;
      }
      remaining.remove_prefix(colon + 1U);
    }
  }
  return "vim";
}

void send_clipboard_sync(std::optional<base::FileDescriptor> const view_descriptor,
                         ClipboardEntry const& entry, std::string_view const source_label) {
  if (!view_descriptor.has_value()) {
    return;
  }
  clipboard_wire::ClipboardSyncPayload message;
  message.set_entry_id(entry.metadata.id.value());
  message.set_sequence(entry.metadata.sequence);
  message.set_sha256_hex(entry.metadata.sha256_hex);
  message.set_source(std::string(source_label));
  message.set_text(entry.text);
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(message, &json).ok()) {
    return;
  }
  if (json.size() + 1U > MAX_PANE_VIEW_FRAME_SIZE) {
    std::cerr << "workspace_parent: skipping browser clipboard sync for oversized JSON payload ("
              << json.size() << " bytes)\n";
    return;
  }
  try {
    write_all(*view_descriptor, encode_pane_view_frame(PaneViewClipboardSync{.payload = json}));
  } catch (std::invalid_argument const& error) {
    std::cerr << "workspace_parent: failed to encode clipboard sync frame: " << error.what()
              << '\n';
  }
}

struct ClipboardBroadcastOptions {
  std::string_view source_label;
  bool sync_browser = true;
  std::optional<EditorPaneIdentity> exclude_editor = std::nullopt;
};

void broadcast_clipboard_change(ClipboardContext& clipboard,
                                std::optional<base::FileDescriptor> const view_descriptor,
                                ClipboardEntry const& entry,
                                ClipboardBroadcastOptions const& options) {
  if (options.sync_browser) {
    send_clipboard_sync(view_descriptor, entry, options.source_label);
  }
  if (clipboard.ipc != nullptr) {
    clipboard.ipc->broadcast_clipboard_update(entry.text, options.exclude_editor);
  }
}

void publish_parent_status(TrayManager const& trays, ParentCommandDispatcher const& dispatcher,
                           AgentContext const& agent, ClipboardContext const& clipboard,
                           std::optional<base::FileDescriptor> const status_descriptor) {
  if (!status_descriptor.has_value()) {
    return;
  }

  WorktreeManagementOverlay const* const worktree_overlay =
      (agent.overlay == nullptr && clipboard.overlay == nullptr)
          ? trays.active_worktree_management_overlay()
          : nullptr;
  ParentStatus const status{
      .command_mode = dispatcher.command_mode(),
      .active_tray = trays.active_id(),
      .overlay = active_overlay_kind(trays, agent, clipboard),
      .worktree_overlay_start_row =
          worktree_overlay == nullptr
              ? std::nullopt
              : std::optional<int>(worktree_overlay->preview_request().has_value()
                                       ? 0
                                       : worktree_overlay->opaque_region_start_row()),
      .worktree_overlay_controls = worktree_controls(trays, worktree_overlay),
      .pane_mode =
          dispatcher.pane_close_pending() ? ParentPaneMode::CLOSE_CONFIRM : active_pane_mode(trays),
      .pane_selected_nodes = active_pane_selected_nodes(trays),
      .agent_queue = build_agent_queue_status(agent),
      .clipboard = build_clipboard_status(clipboard),
      .worktree_launch_provider =
          (worktree_overlay != nullptr && agent.pending_tray_launch.has_value())
              ? std::optional<std::string>(
                    agent_provider_display_name(agent.pending_tray_launch->provider))
              : std::nullopt,
      .file_search = build_file_search_status(trays, clipboard.file_search),
  };
  ParentPaneView const pane_view{
      .layout = trays.active_pane_layout(),
      .focused_pane = trays.active_focused_pane_id(),
      .maximized = trays.active_focused_pane_is_maximized(),
      .selection = trays.active_pane_selection(),
      .move = trays.active_pane_move_session(),
  };
  std::string message = serialize_parent_status(status, pane_view);
  message.push_back('\n');
  write_all(*status_descriptor, message);
}

void write_active_surface_input(TrayManager& trays, AgentContext& agent,
                                ClipboardContext& clipboard, std::string_view const bytes) {
  if (clipboard.overlay != nullptr) {
    clipboard.overlay->write_input(bytes);
    return;
  }
  if (agent.overlay != nullptr) {
    agent.overlay->write_input(bytes);
    return;
  }
  WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
  if (overlay != nullptr) {
    overlay->write_input(bytes);
    return;
  }
  std::string const tray_key = trays.active_id().key();
  PaneId const pane_id = trays.active_focused_pane_id();
  bool const had_foreground = trays.pane_has_foreground_process(tray_key, pane_id);
  trays.write_input(bytes);
  if (had_foreground) {
    agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
  }
}

bool agent_overlay_previews_pane(AgentContext const& agent, std::string_view const tray_key,
                                 PaneId const pane_id) {
  if (agent.overlay == nullptr) {
    return false;
  }
  std::optional<AgentSessionId> const highlighted = agent.overlay->highlighted_session_id();
  if (!highlighted.has_value()) {
    return false;
  }
  AgentSession const* const session = agent.runtime.find(*highlighted);
  return session != nullptr && session->state != AgentSessionState::ARCHIVED &&
         session->location.tray_key == tray_key && session->location.pane_id == pane_id;
}

std::string render_agent_picker_preview(TrayManager const& trays, AgentContext const& agent) {
  if (agent.overlay == nullptr) {
    return {};
  }
  base::TerminalSize const region = agent.overlay->available_region_above();
  if (region.rows <= 0 || region.cols <= 0) {
    return {};
  }

  auto clear_rows = [&](int const start_row) {
    std::string blank("\x1b[0m");
    for (int row = start_row; row < region.rows; ++row) {
      blank += "\x1b[" + std::to_string(row + 1) + ";1H\x1b[2K";
    }
    return blank;
  };

  auto format_header = [&](std::string title) {
    auto const width = static_cast<std::size_t>(region.cols);
    if (title.size() > width) {
      title.resize(width);
    } else if (title.size() < width) {
      title.resize(width, ' ');
    }
    return "\x1b[?25l\x1b[1;1H\x1b[48;5;236m\x1b[38;5;252m" + title + "\x1b[0m";
  };

  std::optional<AgentSessionId> const highlighted = agent.overlay->highlighted_session_id();
  AgentSession const* const session =
      highlighted.has_value() ? agent.runtime.find(*highlighted) : nullptr;
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED) {
    std::string output = clear_rows(1);
    std::string label = "Agent Preview: ";
    if (session == nullptr) {
      label += "(no active agent selected)";
    } else {
      label += std::string(agent_provider_display_name(session->provider)) + " | " +
               session->location.tray_label + " (archived - no live pane)";
    }
    output += format_header(std::move(label));
    return output;
  }

  base::TerminalSize const content_size{
      .rows = std::max(0, region.rows - 1),
      .cols = region.cols,
  };
  std::optional<std::string> const pane_preview =
      trays.pane_preview_output(session->location.tray_key, session->location.pane_id,
                                TerminalPosition{.row = 1, .column = 0}, content_size);
  if (!pane_preview.has_value()) {
    std::string output = clear_rows(1);
    output += format_header(
        "Agent Preview: " + std::string(agent_provider_display_name(session->provider)) + " | " +
        session->location.tray_label + " (pane closed)");
    return output;
  }

  std::string header = "Preview: " + std::string(agent_provider_display_name(session->provider)) +
                       " | " + std::string(agent_state_label(session->state)) + " | " +
                       session->location.tray_label + " | pane " +
                       std::to_string(session->location.pane_id.value());
  if (session->prompt_snippet.has_value()) {
    header += " | " + *session->prompt_snippet;
  }
  return *pane_preview + format_header(std::move(header));
}

void maybe_redraw_agent_picker_preview(TrayManager const& trays, AgentContext& agent,
                                       bool const force) {
  if (agent.overlay == nullptr) {
    agent.preview_redraw_dirty = false;
    return;
  }
  constexpr auto PREVIEW_REDRAW_INTERVAL = std::chrono::milliseconds(50);
  auto const now = std::chrono::steady_clock::now();
  if (!force && agent.last_preview_redraw_at != std::chrono::steady_clock::time_point{} &&
      (now - agent.last_preview_redraw_at) < PREVIEW_REDRAW_INTERVAL) {
    agent.preview_redraw_dirty = true;
    return;
  }
  write_all(PARENT_OUTPUT_DESCRIPTOR, render_agent_picker_preview(trays, agent));
  write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
  agent.last_preview_redraw_at = now;
  agent.preview_redraw_dirty = false;
}

void redraw_active_surface(TrayManager const& trays, AgentContext const& agent,
                           ClipboardContext const& clipboard, bool const browser_pane_view) {
  if (clipboard.overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    write_all(PARENT_OUTPUT_DESCRIPTOR, clipboard.overlay->redraw_output());
    return;
  }
  if (agent.overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    write_all(PARENT_OUTPUT_DESCRIPTOR, render_agent_picker_preview(trays, agent));
    write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
    return;
  }
  WorktreeManagementOverlay const* const overlay = trays.active_worktree_management_overlay();
  if (browser_pane_view) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    if (overlay != nullptr) {
      write_all(PARENT_OUTPUT_DESCRIPTOR,
                trays.active_worktree_management_overlay_redraw_output(true));
    }
    return;
  }
  write_all(PARENT_OUTPUT_DESCRIPTOR, trays.active_redraw_output());
  if (overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR,
              trays.active_worktree_management_overlay_redraw_output(true));
  }
}

std::filesystem::path current_parent_executable() {
  std::error_code error;
  std::filesystem::path const executable = std::filesystem::read_symlink("/proc/self/exe", error);
  if (error != std::error_code{}) {
    throw std::filesystem::filesystem_error("resolve workspace parent executable", "/proc/self/exe",
                                            error);
  }
  return executable;
}

bool reconcile_closed_or_missing_panes(TrayManager& trays, AgentContext& agent) {
  AgentSessionTimestamp const now = current_agent_timestamp();
  bool changed = false;
  std::vector<std::string> const destroyed = trays.take_destroyed_tray_keys();
  for (std::string const& tray_key : destroyed) {
    changed = agent.runtime.archive_tray(tray_key, now) > 0U || changed;
  }
  std::size_t const reconciled_missing = agent.runtime.reconcile_missing_panes(
      [&trays](std::string_view const tray_key) {
        return trays.tray_snapshot(tray_key).has_value();
      },
      [&trays](std::string_view const tray_key, PaneId const pane_id) {
        return trays.has_pane(tray_key, pane_id);
      },
      now);
  std::erase_if(agent.pane_status_parsers, [&trays](auto const& entry) {
    return !trays.has_pane(entry.first.first, entry.first.second);
  });
  return changed || reconciled_missing > 0U;
}

std::optional<TrayNumber> parse_anonymous_tray_number(std::string_view const tray_key) {
  constexpr std::string_view PREFIX = "anonymous:";
  if (!tray_key.starts_with(PREFIX)) {
    return std::nullopt;
  }
  std::string_view const suffix = tray_key.substr(PREFIX.size());
  int value = 0;
  auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
  if (ec != std::errc{} || ptr != suffix.data() + suffix.size()) {
    return std::nullopt;
  }
  return TrayNumber::from_int(value);
}

std::optional<AgentSessionLocation> resolve_pane_location(TrayManager const& trays,
                                                          std::string_view const tray_key,
                                                          PaneId const pane_id) {
  if (!trays.has_pane(tray_key, pane_id)) {
    return std::nullopt;
  }
  std::optional<TraySnapshot> const snapshot = trays.tray_snapshot(tray_key);
  if (!snapshot.has_value()) {
    return std::nullopt;
  }
  return AgentSessionLocation{
      .tray_key = snapshot->id.key(),
      .tray_label = snapshot->id.label(),
      .workspace_path = snapshot->working_directory,
      .pane_id = pane_id,
  };
}

void reload_agent_overlay_if_open(AgentContext& agent,
                                  std::optional<AgentSessionId> const& keep_id = std::nullopt) {
  if (agent.overlay == nullptr) {
    return;
  }
  AgentPickerView const view = agent.overlay->view();
  agent.overlay->reload(
      view, build_agent_picker_rows(agent.runtime, view, current_agent_timestamp()), keep_id);
}

bool wait_for_pane_prompt_ready(TrayManager& trays, TrayId const& tray_id, PaneId const pane_id,
                                std::optional<base::FileDescriptor> const view_descriptor) {
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
  while (std::chrono::steady_clock::now() < deadline) {
    if (trays.pane_is_prompt_ready(tray_id.key(), pane_id)) {
      return true;
    }
    std::vector<TrayPaneOutputSource> const sources = trays.output_sources();
    std::optional<base::FileDescriptor> pane_fd;
    for (TrayPaneOutputSource const& source : sources) {
      if (source.tray_id == tray_id && source.pane_id == pane_id) {
        pane_fd = source.file_descriptor;
        break;
      }
    }
    if (!pane_fd.has_value()) {
      return false;
    }
    pollfd pfd{.fd = pane_fd->value(), .events = POLLIN, .revents = 0};
    if (::poll(&pfd, 1, 25) > 0 && (pfd.revents & POLLIN) != 0) {
      std::optional<std::string> const output = trays.read_output(tray_id, pane_id);
      if (output.has_value() && !output->empty() && view_descriptor.has_value()) {
        write_all(*view_descriptor, encode_pane_view_frame(PaneViewOutput{
                                        .tray_key = tray_id.key(),
                                        .pane_id = pane_id,
                                        .bytes = *output,
                                    }));
      }
    }
  }
  return trays.pane_is_prompt_ready(tray_id.key(), pane_id);
}

bool drain_agent_provider_events(TrayManager const& trays, AgentContext& agent) {
  bool any_state_changed = false;
  AgentSessionTimestamp const event_now = current_agent_timestamp();
  for (std::string const& message : agent.event_channel->read_messages()) {
    AgentProviderEventRouteResult const routed = agent.runtime.handle_provider_event(
        message, AgentProviderEventRouteContext{
                     .received_at = event_now,
                     // Completions always enter Unread until the user focuses onto the pane or
                     // explicitly acknowledges it with Hold Esc + J.
                     .is_pane_visible = [](std::string_view, PaneId) { return false; },
                     .resolve_pane_location =
                         [&trays](std::string_view const tray_key, PaneId const pane_id) {
                           return resolve_pane_location(trays, tray_key, pane_id);
                         },
                     .allocate_session_id = {},
                 });
    any_state_changed = routed.state_changed || any_state_changed;
  }
  return any_state_changed;
}

struct FocusOrResumeResult {
  bool changed = false;
  bool sources_invalidated = false;
};

bool pane_available_for_resume(TrayManager const& trays, AgentContext const& agent,
                               std::string_view const tray_key, PaneId const pane_id,
                               AgentSessionId const& resuming_id) {
  if (!trays.pane_is_prompt_ready(tray_key, pane_id)) {
    return false;
  }
  AgentSession const* const occupant = agent.runtime.find_active_for_pane(tray_key, pane_id);
  if (occupant == nullptr || occupant->id == resuming_id) {
    return true;
  }
  return occupant->state != AgentSessionState::WORKING &&
         occupant->state != AgentSessionState::NEEDS_ACTION;
}

PaneSplitAxis auto_split_axis_for_pane(TrayManager const& trays, std::string_view const tray_key,
                                       PaneId const pane_id) {
  std::optional<TerminalSize> const size = trays.pane_size(tray_key, pane_id);
  if (!size.has_value()) {
    return PaneSplitAxis::LEFT_TO_RIGHT;
  }
  return choose_balanced_split_axis(*size);
}

FocusOrResumeResult focus_or_resume_session(
    AgentSessionId const& session_id, TrayManager& trays, AgentContext& agent,
    std::optional<base::FileDescriptor> const view_descriptor) {
  AgentSession const* const existing = agent.runtime.find(session_id);
  if (existing == nullptr) {
    return {};
  }
  AgentSession const session = *existing;
  bool const needs_resume = session.state == AgentSessionState::ARCHIVED ||
                            (session.state == AgentSessionState::NEEDS_ACTION &&
                             session.needs_action_reason == AgentNeedsActionReason::INTERRUPTED) ||
                            !trays.has_pane(session.location.tray_key, session.location.pane_id);

  if (!needs_resume) {
    bool const was_already_focused = session.location.tray_key == trays.active_id().key() &&
                                     session.location.pane_id == trays.active_focused_pane_id();
    bool const focused = trays.focus_tray_pane(session.location.tray_key, session.location.pane_id);
    bool const now_focused = session.location.tray_key == trays.active_id().key() &&
                             session.location.pane_id == trays.active_focused_pane_id();
    bool const acknowledged =
        !was_already_focused && now_focused &&
        agent.runtime.acknowledge_focused_pane(session.location.tray_key, session.location.pane_id,
                                               current_agent_timestamp());
    return {.changed = focused || acknowledged, .sources_invalidated = false};
  }

  // Validate resumability before switching trays or creating panes so a doomed resume never
  // leaves behind orphan panes.
  if (!session.provider_session_id.has_value()) {
    agent.runtime.mark_resume_failure(session_id,
                                      AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE,
                                      "Resume unavailable: provider session ID missing");
    return {.changed = true, .sources_invalidated = false};
  }
  if (!session.location.workspace_path.empty()) {
    std::error_code error;
    if (!std::filesystem::exists(session.location.workspace_path, error)) {
      agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::WORKSPACE_UNAVAILABLE,
                                        "Resume unavailable: workspace directory no longer exists");
      return {.changed = true, .sources_invalidated = false};
    }
  }

  AgentSessionTimestamp const now = current_agent_timestamp();
  bool sources_invalidated = false;

  // Choose destination pane: prefer original tray/pane if available, otherwise select or recreate
  // the tray and split a fresh pane if the focused pane is unavailable.
  std::optional<AgentSessionLocation> target;
  if (trays.has_pane(session.location.tray_key, session.location.pane_id) &&
      pane_available_for_resume(trays, agent, session.location.tray_key, session.location.pane_id,
                                session_id)) {
    static_cast<void>(trays.focus_tray_pane(session.location.tray_key, session.location.pane_id));
    target = resolve_pane_location(trays, session.location.tray_key, session.location.pane_id);
  } else {
    if (std::optional<TraySnapshot> const tray_snap =
            trays.tray_snapshot(session.location.tray_key);
        tray_snap.has_value()) {
      if (tray_snap->id.kind() == TrayIdKind::ANONYMOUS) {
        static_cast<void>(trays.switch_to(tray_snap->id.anonymous_number()));
      } else {
        static_cast<void>(trays.switch_to_worktree(tray_snap->id.worktree_root()));
      }
    } else if (session.location.tray_key.starts_with("worktree:") &&
               !session.location.workspace_path.empty()) {
      try {
        static_cast<void>(trays.switch_to_worktree(session.location.workspace_path));
        sources_invalidated = true;
      } catch (std::exception const& error) {
        agent.runtime.mark_resume_failure(session_id,
                                          AgentResumeFailureReason::WORKSPACE_UNAVAILABLE,
                                          "Resume unavailable: " + std::string(error.what()));
        return {.changed = true, .sources_invalidated = false};
      }
    } else if (std::optional<TrayNumber> const number =
                   parse_anonymous_tray_number(session.location.tray_key);
               number.has_value()) {
      static_cast<void>(trays.switch_to(*number));
      sources_invalidated = true;
    }

    if (!pane_available_for_resume(trays, agent, trays.active_id().key(),
                                   trays.active_focused_pane_id(), session_id)) {
      PaneSplitAxis const axis =
          auto_split_axis_for_pane(trays, trays.active_id().key(), trays.active_focused_pane_id());
      PaneId const new_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
      sources_invalidated = true;
      static_cast<void>(
          wait_for_pane_prompt_ready(trays, trays.active_id(), new_pane, view_descriptor));
    }
    target = resolve_pane_location(trays, trays.active_id().key(), trays.active_focused_pane_id());
  }

  if (!target.has_value()) {
    agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                      "Resume failed: unable to locate destination pane");
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }

  AgentResumePlan const plan =
      agent.runtime.prepare_resume(session_id, *target, *agent.event_channel);
  if (plan.error.has_value()) {
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  if (!trays.launch_command_in_pane(target->tray_key, target->pane_id, plan.command)) {
    agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                      "Resume failed: destination pane is busy");
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  static_cast<void>(agent.runtime.commit_resume(session_id, *target, now));
  return {.changed = true, .sources_invalidated = sources_invalidated};
}

void redraw_overlay_if_active(TrayManager& trays, ParentCommandDispatcher const& command_dispatcher,
                              AgentContext const& agent, ClipboardContext const& clipboard,
                              std::optional<base::FileDescriptor> const status_descriptor,
                              bool const browser_pane_view, bool const status_published) {
  if (clipboard.overlay != nullptr) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
    }
    redraw_active_surface(trays, agent, clipboard, browser_pane_view);
    return;
  }
  if (agent.overlay != nullptr) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
    }
    redraw_active_surface(trays, agent, clipboard, browser_pane_view);
    return;
  }
  WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
  if (overlay == nullptr) {
    return;
  }
  if (overlay->take_full_redraw_request()) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
    }
    redraw_active_surface(trays, agent, clipboard, browser_pane_view);
  } else {
    write_all(PARENT_OUTPUT_DESCRIPTOR,
              trays.active_worktree_management_overlay_redraw_output(true));
  }
}

bool dispatch_parent_command(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                             AgentContext& agent, ClipboardContext& clipboard,
                             ParentInputCommand const& command, TerminalSize const size,
                             std::optional<base::FileDescriptor> const status_descriptor,
                             bool const browser_pane_view, bool& status_published) {
  if (clipboard.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      clipboard.overlay.reset();
      publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, clipboard, browser_pane_view);
      return true;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      if (nav->navigation == OverlayNavigation::TAB ||
          nav->navigation == OverlayNavigation::BACKTAB) {
        ClipboardView const next_view = next_clipboard_view(
            clipboard.overlay->view(), nav->navigation == OverlayNavigation::BACKTAB);
        clipboard.overlay->reload(next_view,
                                  build_clipboard_picker_rows(clipboard.manager, next_view,
                                                              current_clipboard_timestamp_ms()),
                                  std::nullopt, clipboard_preview_command(clipboard));
        publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
        status_published = true;
        redraw_active_surface(trays, agent, clipboard, browser_pane_view);
        return true;
      }
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          clipboard.overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          clipboard.overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          clipboard.overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          clipboard.overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          clipboard.overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    if (std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
      clipboard.overlay.reset();
    } else {
      return false;
    }
  }
  if (agent.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      bool closed_overlay = false;
      if (agent.runtime.pending_archive_confirmation().has_value()) {
        agent.runtime.cancel_archive_confirmation();
      } else {
        agent.overlay.reset();
        agent.pending_existing_session_quote.reset();
        closed_overlay = true;
      }
      publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, clipboard, browser_pane_view);
      return closed_overlay;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      if (nav->navigation == OverlayNavigation::TAB ||
          nav->navigation == OverlayNavigation::BACKTAB) {
        agent.runtime.cancel_archive_confirmation();
        AgentPickerView const next_view = agent.overlay->view() == AgentPickerView::RECENT
                                              ? AgentPickerView::ARCHIVE
                                              : AgentPickerView::RECENT;
        agent.overlay->reload(next_view, build_agent_picker_rows(agent.runtime, next_view,
                                                                 current_agent_timestamp()));
        publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
        status_published = true;
        redraw_active_surface(trays, agent, clipboard, browser_pane_view);
        return true;
      }
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          agent.overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          agent.overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          agent.overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          agent.overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          agent.overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    if (std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
      agent.runtime.cancel_archive_confirmation();
      agent.overlay.reset();
    } else {
      return false;
    }
  } else if (std::holds_alternative<EscapeCommand>(command) &&
             agent.runtime.pending_archive_confirmation().has_value()) {
    agent.runtime.cancel_archive_confirmation();
    publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
    status_published = true;
    return false;
  }

  if (std::holds_alternative<SwitchAnonymousTrayCommand>(command) ||
      std::holds_alternative<SwitchPreviousTrayCommand>(command) ||
      std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
    agent.runtime.cancel_archive_confirmation();
    agent.pending_tray_launch.reset();
  }
  if (std::holds_alternative<EscapeCommand>(command) &&
      trays.active_worktree_management_overlay() != nullptr) {
    agent.pending_tray_launch.reset();
  }

  std::string const before_tray_key = trays.active_id().key();
  PaneId const before_focused_pane = trays.active_focused_pane_id();
  ParentCommandDispatchEffects const effects = command_dispatcher.dispatch(command, size);
  bool const reconciled = reconcile_closed_or_missing_panes(trays, agent);
  std::string const after_tray_key = trays.active_id().key();
  PaneId const after_focused_pane = trays.active_focused_pane_id();
  bool const focused_onto_pane =
      (after_tray_key != before_tray_key || after_focused_pane != before_focused_pane) &&
      agent.overlay == nullptr && clipboard.overlay == nullptr &&
      trays.active_worktree_management_overlay() == nullptr;
  bool const acknowledged =
      focused_onto_pane && agent.runtime.acknowledge_focused_pane(
                               after_tray_key, after_focused_pane, current_agent_timestamp());
  if (effects.publish_status || reconciled || acknowledged) {
    publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
    status_published = true;
  }
  if (effects.redraw) {
    redraw_active_surface(trays, agent, clipboard, browser_pane_view);
  }
  return effects.trays_destroyed || effects.output_sources_invalidated;
}

struct ArchivePaneTeardownResult {
  bool closed_pane = false;
};

ArchivePaneTeardownResult close_or_stop_archived_session_pane(
    TrayManager& trays, AgentContext& agent, AgentSessionLocation const& location) {
  if (agent.runtime.find_active_for_pane(location.tray_key, location.pane_id) != nullptr) {
    return {};
  }
  std::string const before_tray = trays.active_id().key();
  PaneId const before_pane = trays.active_focused_pane_id();
  if (trays.close_pane(location.tray_key, location.pane_id)) {
    agent.pane_status_parsers.erase({location.tray_key, location.pane_id});
    std::string const after_tray = trays.active_id().key();
    PaneId const after_pane = trays.active_focused_pane_id();
    if ((after_tray != before_tray || after_pane != before_pane) && agent.overlay == nullptr &&
        trays.active_worktree_management_overlay() == nullptr) {
      static_cast<void>(agent.runtime.acknowledge_focused_pane(after_tray, after_pane,
                                                               current_agent_timestamp()));
    }
    return {.closed_pane = true};
  }
  if (std::optional<base::ProcessId> const pgid =
          trays.terminate_pane_foreground(location.tray_key, location.pane_id);
      pgid.has_value()) {
    agent.pending_kills.push_back(PendingProcessKill{
        .tray_key = location.tray_key,
        .pane_id = location.pane_id,
        .process_group = *pgid,
        .escalate_at = std::chrono::steady_clock::now() + ARCHIVE_STOP_GRACE_PERIOD,
    });
  }
  return {.closed_pane = false};
}

void process_pending_kills(TrayManager const& trays, AgentContext& agent) {
  if (agent.pending_kills.empty()) {
    return;
  }
  auto const now = std::chrono::steady_clock::now();
  std::vector<PendingProcessKill> remaining;
  remaining.reserve(agent.pending_kills.size());
  for (PendingProcessKill& pending : agent.pending_kills) {
    std::optional<base::ProcessId> const current_pgid =
        trays.pane_foreground_process_group(pending.tray_key, pending.pane_id);
    if (!current_pgid.has_value() || *current_pgid != pending.process_group) {
      continue;
    }
    if (now >= pending.escalate_at) {
      static_cast<void>(::kill(-pending.process_group.value(), SIGKILL));
      continue;
    }
    remaining.push_back(std::move(pending));
  }
  agent.pending_kills = std::move(remaining);
}

void process_pending_delayed_writes(TrayManager& trays, AgentContext& agent) {
  if (agent.pending_delayed_writes.empty()) {
    return;
  }
  auto const now = std::chrono::steady_clock::now();
  std::vector<PendingDelayedWrite> remaining;
  remaining.reserve(agent.pending_delayed_writes.size());
  for (PendingDelayedWrite& pending : agent.pending_delayed_writes) {
    if (now < pending.send_at) {
      remaining.push_back(std::move(pending));
      continue;
    }
    if (trays.write_pane_input(pending.tray_key, pending.pane_id, pending.bytes)) {
      agent.runtime.record_pane_activity(pending.tray_key, pending.pane_id,
                                         current_agent_timestamp());
    }
  }
  agent.pending_delayed_writes = std::move(remaining);
}

void process_pending_pane_pastes(TrayManager& trays, AgentContext& agent) {
  if (agent.pending_pane_pastes.empty()) {
    return;
  }
  std::vector<PendingPanePaste> remaining;
  remaining.reserve(agent.pending_pane_pastes.size());
  std::vector<std::pair<std::string, PaneId>> busy_panes;
  for (PendingPanePaste& paste : agent.pending_pane_pastes) {
    std::pair<std::string, PaneId> const key{paste.tray_key, paste.pane_id};
    if (std::ranges::find(busy_panes, key) != busy_panes.end()) {
      remaining.push_back(std::move(paste));
      continue;
    }
    if (paste.offset < paste.payload.size()) {
      std::string_view const slice(paste.payload.data() + paste.offset,
                                   paste.payload.size() - paste.offset);
      std::optional<std::size_t> const written =
          trays.write_pane_input_nonblocking_chunk(paste.tray_key, paste.pane_id, slice);
      if (!written.has_value()) {
        // Target pane exited or errored; drop this paste without blocking.
        continue;
      }
      paste.offset += *written;
    }
    if (paste.offset < paste.payload.size()) {
      busy_panes.push_back(key);
      remaining.push_back(std::move(paste));
      continue;
    }
    if (paste.submit_enter_after) {
      agent.pending_delayed_writes.push_back(PendingDelayedWrite{
          .tray_key = std::move(paste.tray_key),
          .pane_id = paste.pane_id,
          .bytes = "\r",
          .send_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(60),
      });
    }
  }
  agent.pending_pane_pastes = std::move(remaining);
}

struct PanePasteRequest {
  std::string_view tray_key;
  PaneId pane_id;
  std::string_view text;
  bool submit_enter_after = false;
};

bool enqueue_pane_paste(TrayManager& trays, AgentContext& agent, PanePasteRequest const request) {
  std::optional<std::string> payload =
      trays.build_pane_paste_payload(request.tray_key, request.pane_id, request.text);
  if (!payload.has_value()) {
    return false;
  }
  agent.pending_pane_pastes.push_back(PendingPanePaste{
      .tray_key = std::string(request.tray_key),
      .pane_id = request.pane_id,
      .payload = std::move(*payload),
      .offset = 0U,
      .submit_enter_after = request.submit_enter_after,
  });
  process_pending_pane_pastes(trays, agent);
  return true;
}

void open_agent_picker_for_quote(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, ClipboardContext& clipboard,
                                 QuotedPromptContext quoted, TerminalSize const size) {
  agent.runtime.cancel_archive_confirmation();
  dispatcher.cancel_pending_pane_close();
  clipboard.overlay.reset();
  trays.clear_active_worktree_management_overlay();
  agent.pending_tray_launch.reset();
  agent.pending_existing_session_quote = std::move(quoted);
  agent.overlay = AgentSessionOverlay::start(
      agent.fzf_executable, AgentPickerView::RECENT,
      build_agent_picker_rows(agent.runtime, AgentPickerView::RECENT, current_agent_timestamp()),
      size, std::nullopt, std::string("Send Quote to Agent"));
}

struct ParentChannels {
  std::optional<base::FileDescriptor> status;
  std::optional<base::FileDescriptor> view;
};

ClipboardSource parse_clipboard_source(std::string_view const source) {
  if (source == "editor") {
    return ClipboardSource::EDITOR;
  }
  if (source == "client") {
    return ClipboardSource::CLIENT_EXTENSION;
  }
  if (source == "fileSearch") {
    return ClipboardSource::FILE_SEARCH;
  }
  if (source == "promote") {
    return ClipboardSource::PROMOTE;
  }
  return ClipboardSource::PANE_SELECTION;
}

struct AgentLaunchResult {
  bool launched = false;
  bool sources_invalidated = false;
  bool redraw = false;
};

AgentLaunchResult launch_agent_in_active_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    ClipboardContext const& clipboard, AgentProvider const provider,
    std::optional<std::string> initial_prompt, ParentChannels const channels) {
  AgentLaunchResult result;
  AgentSessionTimestamp const now = current_agent_timestamp();
  std::string const active_tray_key = trays.active_id().key();
  PaneId target_pane = trays.active_focused_pane_id();
  if (trays.pane_prompt_generation(active_tray_key, target_pane) > 0U &&
      trays.pane_has_foreground_process(active_tray_key, target_pane)) {
    PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, target_pane);
    target_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
    result.sources_invalidated = true;
    result.redraw = true;
    publish_parent_status(trays, dispatcher, agent, clipboard, channels.status);
    static_cast<void>(
        wait_for_pane_prompt_ready(trays, trays.active_id(), target_pane, channels.view));
  }
  std::optional<AgentSessionLocation> const loc =
      resolve_pane_location(trays, active_tray_key, target_pane);
  if (!loc.has_value()) {
    return result;
  }
  AgentLaunchPlan const plan = agent.runtime.prepare_launch(
      provider, *loc, trays.pane_is_prompt_ready(active_tray_key, target_pane),
      *agent.event_channel, now, std::move(initial_prompt));
  if (plan.session_id.has_value()) {
    if (!trays.launch_command_in_pane(loc->tray_key, loc->pane_id, plan.command)) {
      agent.runtime.rollback_launch(*plan.session_id);
      agent.runtime.set_status_notice("Pane is busy or shell prompt is not ready");
      return result;
    }
    result.launched = true;
  }
  return result;
}

bool switch_to_tray_by_key(TrayManager& trays, std::string_view const tray_key) {
  if (tray_key.empty() || tray_key == trays.active_id().key()) {
    return true;
  }
  if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(tray_key); snap.has_value()) {
    if (snap->id.kind() == TrayIdKind::ANONYMOUS) {
      static_cast<void>(trays.switch_to(snap->id.anonymous_number()));
    } else {
      static_cast<void>(trays.switch_to_worktree(snap->id.worktree_root()));
    }
    return true;
  }
  if (std::optional<TrayNumber> const number = parse_anonymous_tray_number(tray_key);
      number.has_value()) {
    static_cast<void>(trays.switch_to(*number));
    return true;
  }
  constexpr std::string_view WORKTREE_PREFIX = "worktree:";
  if (tray_key.starts_with(WORKTREE_PREFIX)) {
    std::filesystem::path const root(tray_key.substr(WORKTREE_PREFIX.size()));
    std::error_code error;
    if (std::filesystem::exists(root, error)) {
      static_cast<void>(trays.switch_to_worktree(root));
      return true;
    }
  }
  return false;
}

bool open_tray_selector_for_agent(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, ClipboardContext& clipboard,
                                  AgentProvider const provider,
                                  std::optional<QuotedPromptContext> quoted,
                                  TerminalSize const size) {
  agent.runtime.cancel_archive_confirmation();
  dispatcher.cancel_pending_pane_close();
  agent.overlay.reset();
  clipboard.overlay.reset();
  agent.pending_tray_launch = PendingTrayAgentLaunch{
      .provider = provider,
      .quoted = std::move(quoted),
  };
  if (trays.active_worktree_management_overlay() == nullptr) {
    static_cast<void>(dispatcher.dispatch(ToggleWorktreeOverlayCommand{}, size));
  }
  return true;
}

bool handle_clipboard_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, ClipboardContext& clipboard,
                                     std::string_view const payload, TerminalSize const size,
                                     ParentChannels const channels) {
  clipboard_wire::BrowserClipboardAction action;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &action, options).ok()) {
    return false;
  }

  std::string_view const kind = action.action();
  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;
  std::int64_t const now_ms = current_clipboard_timestamp_ms();

  if (kind == "togglePicker") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (clipboard.overlay != nullptr) {
      clipboard.overlay.reset();
    } else {
      agent.overlay.reset();
      trays.clear_active_worktree_management_overlay();
      clipboard.manager.reload_if_changed();
      clipboard.manager.clear_notice();
      clipboard.overlay = ClipboardOverlay::start(
          clipboard.fzf_executable, ClipboardView::ALL,
          build_clipboard_picker_rows(clipboard.manager, ClipboardView::ALL, now_ms), size,
          std::nullopt, clipboard_preview_command(clipboard));
    }
    publish = true;
    redraw = true;
    sources_invalidated = true;
  } else if (kind == "copy" || kind == "syncFromClient") {
    std::string copy_text = action.text();
    ClipboardSource source = kind == "syncFromClient" ? ClipboardSource::CLIENT_EXTENSION
                                                      : parse_clipboard_source(action.source());
    if (kind == "copy" && copy_text.empty() && clipboard.ipc != nullptr) {
      if (std::optional<EditorVisualSelection> const sel = clipboard.ipc->request_visual_selection(
              trays.active_id().key(), trays.active_focused_pane_id());
          sel.has_value() && !sel->text.empty()) {
        copy_text = sel->text;
        source = ClipboardSource::EDITOR;
      }
    }
    ClipboardPushResult const pushed = clipboard.manager.push(copy_text, source, now_ms);
    if (pushed.accepted && pushed.entry.has_value()) {
      if (kind == "copy") {
        clipboard.manager.set_notice("Copied " +
                                     format_clipboard_byte_size(pushed.entry->metadata.byte_size));
        broadcast_clipboard_change(clipboard, channels.view, *pushed.entry,
                                   {.source_label = "editor", .sync_browser = true});
      } else {
        broadcast_clipboard_change(clipboard, channels.view, *pushed.entry,
                                   {.source_label = "client", .sync_browser = false});
      }
      if (clipboard.overlay != nullptr && pushed.changed) {
        ClipboardView const view = clipboard.overlay->view();
        clipboard.overlay->reload(view,
                                  build_clipboard_picker_rows(clipboard.manager, view, now_ms),
                                  std::nullopt, clipboard_preview_command(clipboard));
        redraw = true;
        sources_invalidated = true;
      }
      publish = true;
    } else if (pushed.error.has_value()) {
      publish = true;
    }
  } else if (kind == "paste") {
    clipboard.manager.reload_if_changed();
    std::optional<ClipboardEntry> const top = clipboard.manager.latest();
    if (top.has_value()) {
      std::string const tray_key = trays.active_id().key();
      PaneId const pane_id = trays.active_focused_pane_id();
      if (enqueue_pane_paste(
              trays, agent,
              PanePasteRequest{.tray_key = tray_key, .pane_id = pane_id, .text = top->text})) {
        clipboard.manager.clear_notice();
        if (trays.pane_has_foreground_process(tray_key, pane_id)) {
          agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
        }
      }
    } else {
      clipboard.manager.set_notice("Clipboard is empty");
      publish = true;
    }
  } else if (kind == "promote") {
    std::optional<ClipboardEntryId> target_id;
    if (!action.entry_id().empty()) {
      target_id = ClipboardEntryId(action.entry_id());
    } else if (clipboard.overlay != nullptr) {
      target_id = clipboard.overlay->highlighted_entry_id();
    }
    if (target_id.has_value()) {
      if (std::optional<ClipboardEntry> const promoted =
              clipboard.manager.promote(*target_id, now_ms);
          promoted.has_value()) {
        clipboard.manager.set_notice(
            "Promoted to top (" + format_clipboard_byte_size(promoted->metadata.byte_size) + ")");
        broadcast_clipboard_change(clipboard, channels.view, *promoted,
                                   {.source_label = "promote", .sync_browser = true});
        if (clipboard.overlay != nullptr) {
          clipboard.overlay.reset();
          redraw = true;
          sources_invalidated = true;
        }
        publish = true;
      }
    }
  } else if (kind == "quoteToAgent") {
    std::optional<AgentProvider> const provider = parse_agent_provider_wire_name(action.provider());
    std::optional<ClipboardEntryId> target_id;
    if (!action.entry_id().empty()) {
      target_id = ClipboardEntryId(action.entry_id());
    } else if (clipboard.overlay != nullptr) {
      target_id = clipboard.overlay->highlighted_entry_id();
    }
    if (provider.has_value() && target_id.has_value()) {
      if (std::optional<ClipboardEntry> const item = clipboard.manager.entry(*target_id);
          item.has_value()) {
        clipboard.overlay.reset();
        QuotedPromptContext quoted{
            .text = item->text,
            .source_label =
                "Clipboard (" + format_clipboard_byte_size(item->metadata.byte_size) + ")",
            .language = {},
        };
        if (action.pick_tray()) {
          static_cast<void>(open_tray_selector_for_agent(trays, dispatcher, agent, clipboard,
                                                         *provider, std::move(quoted), size));
        } else {
          send_open_prompt_composer_event(channels.view, *provider, trays.active_id(), quoted);
        }
        publish = true;
        redraw = true;
        sources_invalidated = true;
      }
    }
  } else if (kind == "quoteToExisting") {
    std::optional<ClipboardEntryId> target_id;
    if (!action.entry_id().empty()) {
      target_id = ClipboardEntryId(action.entry_id());
    } else if (clipboard.overlay != nullptr) {
      target_id = clipboard.overlay->highlighted_entry_id();
    }
    if (target_id.has_value()) {
      if (std::optional<ClipboardEntry> const item = clipboard.manager.entry(*target_id);
          item.has_value()) {
        QuotedPromptContext quoted{
            .text = item->text,
            .source_label =
                "Clipboard (" + format_clipboard_byte_size(item->metadata.byte_size) + ")",
            .language = {},
        };
        open_agent_picker_for_quote(trays, dispatcher, agent, clipboard, std::move(quoted), size);
        publish = true;
        redraw = true;
        sources_invalidated = true;
      }
    }
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, clipboard, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, clipboard, true);
  }
  return sources_invalidated;
}

bool handle_file_search_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                       AgentContext& agent, ClipboardContext& clipboard,
                                       std::string_view const payload,
                                       ParentChannels const channels) {
  search_wire::BrowserFileSearchAction action;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &action, options).ok()) {
    return false;
  }

  FileSearchContext& fs = clipboard.file_search;
  std::string_view const kind = action.action();
  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;

  if (kind == "toggle") {
    fs.open = !fs.open;
    fs.notice.reset();
    if (fs.open) {
      trigger_file_search(trays, fs);
    } else {
      fs.runner.cancel();
      fs.searching = false;
    }
    publish = true;
  } else if (kind == "query") {
    fs.notice.reset();
    std::filesystem::path const tray_root = trays.active_snapshot().working_directory;
    if (!action.folder().empty()) {
      std::filesystem::path const expanded = expand_search_folder(action.folder(), tray_root);
      if (expanded == tray_root) {
        fs.folder_override.reset();
      } else {
        fs.folder_override = expanded;
      }
    } else {
      fs.folder_override.reset();
    }
    fs.file_query = action.file_query();
    fs.file_regex = action.file_regex();
    fs.content_query = action.content_query();
    fs.content_regex = action.content_regex();
    trigger_file_search(trays, fs);
    publish = true;
  } else if (kind == "resetFolder") {
    fs.folder_override.reset();
    fs.notice.reset();
    trigger_file_search(trays, fs);
    publish = true;
  } else if (kind == "copySelectedPath") {
    if (!action.path().empty()) {
      std::string copy_path = action.path();
      if (fs.folder_override.has_value()) {
        std::filesystem::path candidate(copy_path);
        if (candidate.is_relative()) {
          copy_path =
              (effective_file_search_root(trays, fs) / candidate).lexically_normal().string();
        }
      }
      ClipboardPushResult const pushed = clipboard.manager.push(
          copy_path, ClipboardSource::FILE_SEARCH, current_clipboard_timestamp_ms());
      if (pushed.accepted && pushed.entry.has_value()) {
        broadcast_clipboard_change(clipboard, channels.view, *pushed.entry,
                                   {.source_label = "fileSearch", .sync_browser = true});
        fs.notice = "Copied path";
      }
      publish = true;
    }
  } else if (kind == "copyAllPaths") {
    if (fs.file_query.empty() && fs.content_query.empty()) {
      fs.notice = "Enter a file or content filter before copying all paths";
      publish = true;
    } else if (!fs.last_response.has_value() || fs.last_response->all_matched_paths.empty()) {
      fs.notice = "No matching files to copy";
      publish = true;
    } else {
      std::size_t const total = fs.last_response->total_matches;
      std::size_t const count =
          std::min(fs.last_response->all_matched_paths.size(), MAX_COPY_ALL_FILE_PATHS);
      std::filesystem::path const resp_root(fs.last_response->root_directory);
      bool const copy_absolute = fs.folder_override.has_value() && !resp_root.empty();
      std::string joined;
      for (std::size_t index = 0U; index < count; ++index) {
        if (index > 0U) {
          joined.push_back('\n');
        }
        std::string const& rel = fs.last_response->all_matched_paths[index];
        if (copy_absolute) {
          joined.append((resp_root / rel).lexically_normal().string());
        } else {
          joined.append(rel);
        }
      }
      ClipboardPushResult const pushed = clipboard.manager.push(
          joined, ClipboardSource::FILE_SEARCH, current_clipboard_timestamp_ms());
      if (pushed.accepted && pushed.entry.has_value()) {
        broadcast_clipboard_change(clipboard, channels.view, *pushed.entry,
                                   {.source_label = "fileSearch", .sync_browser = true});
        if (total > MAX_COPY_ALL_FILE_PATHS) {
          fs.notice = "Copied first " + std::to_string(MAX_COPY_ALL_FILE_PATHS) + " of " +
                      std::to_string(total) + " matching paths (capped)";
        } else {
          fs.notice = "Copied " + std::to_string(count) + " file path" + (count == 1U ? "" : "s");
        }
      }
      publish = true;
    }
  } else if (kind == "openFile") {
    if (!action.path().empty()) {
      fs.notice.reset();
      std::filesystem::path target_path(action.path());
      if (target_path.is_relative()) {
        target_path = (effective_file_search_root(trays, fs) / target_path).lexically_normal();
      }
      std::optional<int> const line =
          action.line() > 0 ? std::optional<int>(action.line()) : std::nullopt;
      std::string const active_tray_key = trays.active_id().key();
      PaneId const focused_pane = trays.active_focused_pane_id();

      bool opened_in_tab = false;
      if (!action.force_new_pane() && clipboard.ipc != nullptr) {
        std::optional<PaneId> editor_pane;
        if (clipboard.ipc->has_editor_in_pane(active_tray_key, focused_pane)) {
          editor_pane = focused_pane;
        } else {
          for (PaneId const candidate : clipboard.ipc->editor_panes_in_tray(active_tray_key)) {
            if (trays.has_pane(active_tray_key, candidate)) {
              editor_pane = candidate;
              break;
            }
          }
        }
        if (editor_pane.has_value()) {
          if (*editor_pane != focused_pane) {
            static_cast<void>(trays.focus_active_pane(*editor_pane));
            redraw = true;
          }
          EditorOpenTabResult const tab_result = clipboard.ipc->request_open_tab(
              active_tray_key, *editor_pane, target_path.string(), line);
          if (tab_result.ok) {
            opened_in_tab = true;
            publish = true;
          } else {
            fs.notice = "Editor tab failed: " + tab_result.error;
            publish = true;
            opened_in_tab = true;
          }
        }
      }

      if (!opened_in_tab) {
        PaneId target_pane = focused_pane;
        bool const must_split = action.force_new_pane() ||
                                (trays.pane_prompt_generation(active_tray_key, target_pane) > 0U &&
                                 trays.pane_has_foreground_process(active_tray_key, target_pane));
        if (must_split) {
          PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, target_pane);
          target_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
          sources_invalidated = true;
          redraw = true;
          publish_parent_status(trays, dispatcher, agent, clipboard, channels.status);
          static_cast<void>(
              wait_for_pane_prompt_ready(trays, trays.active_id(), target_pane, channels.view));
        }
        std::vector<std::string> cmd{configured_editor_executable()};
        if (line.has_value()) {
          cmd.push_back("+" + std::to_string(*line));
        }
        cmd.push_back(target_path.string());
        if (!trays.launch_command_in_pane(active_tray_key, target_pane, cmd)) {
          fs.notice = "Pane is busy or shell prompt is not ready";
        }
        publish = true;
      }
    }
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, clipboard, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, clipboard, true);
  }
  return sources_invalidated;
}

bool handle_agent_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, ClipboardContext& clipboard,
                                 std::string_view const payload, TerminalSize const size,
                                 ParentChannels const channels) {
  agent_wire::BrowserAgentAction action;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &action, options).ok()) {
    return false;
  }

  AgentSessionTimestamp const now = current_agent_timestamp();
  std::string_view const kind = action.action();
  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;

  auto resolve_target_session_id = [&]() -> std::optional<AgentSessionId> {
    if (is_valid_agent_identifier(action.session_id())) {
      return AgentSessionId(action.session_id());
    }
    if (agent.overlay != nullptr) {
      return agent.overlay->highlighted_session_id();
    }
    return std::nullopt;
  };

  if (kind == "toggleSidePane") {
    static_cast<void>(agent.runtime.toggle_side_pane());
    publish = true;
  } else if (kind == "togglePicker") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    agent.pending_existing_session_quote.reset();
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
    } else {
      clipboard.overlay.reset();
      trays.clear_active_worktree_management_overlay();
      agent.overlay = AgentSessionOverlay::start(
          agent.fzf_executable, AgentPickerView::RECENT,
          build_agent_picker_rows(agent.runtime, AgentPickerView::RECENT, now), size);
    }
    publish = true;
    redraw = true;
    sources_invalidated = true;
  } else if (kind == "quoteToExisting") {
    std::optional<QuotedPromptContext> resolved_quoted;
    if (!action.quoted_text().empty()) {
      resolved_quoted = QuotedPromptContext{
          .text = action.quoted_text(),
          .source_label = action.quoted_source().empty() ? "Selection" : action.quoted_source(),
          .language = action.quoted_language(),
      };
    } else if (clipboard.ipc != nullptr) {
      if (std::optional<EditorVisualSelection> const sel = clipboard.ipc->request_visual_selection(
              trays.active_id().key(), trays.active_focused_pane_id());
          sel.has_value() && !sel->text.empty()) {
        std::string label = sel->file;
        if (!label.empty() && sel->start_line > 0) {
          label += ":" + std::to_string(sel->start_line);
          if (sel->end_line > sel->start_line) {
            label += "-" + std::to_string(sel->end_line);
          }
        }
        resolved_quoted = QuotedPromptContext{
            .text = sel->text,
            .source_label = label.empty() ? "Editor selection" : std::move(label),
            .language = sel->filetype,
        };
      }
    }
    if (resolved_quoted.has_value()) {
      open_agent_picker_for_quote(trays, dispatcher, agent, clipboard, std::move(*resolved_quoted),
                                  size);
      publish = true;
      redraw = true;
      sources_invalidated = true;
    } else {
      agent.runtime.set_status_notice("Select text or highlight a clipboard entry before Esc+I");
      publish = true;
    }
  } else if (kind == "injectPrompt") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id();
        id.has_value() && !action.initial_prompt().empty()) {
      if (AgentSession const* const existing = agent.runtime.find(*id); existing != nullptr) {
        AgentSession const session = *existing;
        if (trays.has_pane(session.location.tray_key, session.location.pane_id)) {
          static_cast<void>(
              trays.focus_tray_pane(session.location.tray_key, session.location.pane_id));
          if (enqueue_pane_paste(trays, agent,
                                 PanePasteRequest{
                                     .tray_key = session.location.tray_key,
                                     .pane_id = session.location.pane_id,
                                     .text = action.initial_prompt(),
                                     .submit_enter_after = action.submit(),
                                 })) {
            agent.runtime.record_pane_activity(session.location.tray_key, session.location.pane_id,
                                               now);
            agent.runtime.set_status_notice(
                std::string(action.submit() ? "Sent quote to " : "Pasted quote into ") +
                std::string(agent_provider_display_name(session.provider)));
          } else {
            agent.runtime.set_status_notice("Unable to paste into target agent pane");
          }
          publish = true;
          redraw = true;
        } else {
          agent.runtime.set_status_notice("Target agent pane is no longer open");
          publish = true;
        }
      }
    }
  } else if (kind == "quickJump") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (clipboard.overlay != nullptr) {
      clipboard.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (agent.runtime.acknowledge_focused_pane(trays.active_id().key(),
                                               trays.active_focused_pane_id(), now)) {
      agent.runtime.clear_status_notice();
    } else {
      std::optional<AgentSession> const target =
          agent.runtime.quick_jump(trays.active_id().key(), trays.active_focused_pane_id());
      if (target.has_value()) {
        FocusOrResumeResult const focused =
            focus_or_resume_session(target->id, trays, agent, channels.view);
        sources_invalidated = focused.sources_invalidated || sources_invalidated;
        redraw = true;
      }
    }
    publish = true;
  } else if (kind == "launch") {
    std::optional<AgentProvider> const provider = parse_agent_provider_wire_name(action.provider());
    if (provider.has_value()) {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
      if (clipboard.overlay != nullptr) {
        clipboard.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      if (agent.overlay != nullptr) {
        agent.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      std::optional<QuotedPromptContext> resolved_quoted;
      if (!action.quoted_text().empty()) {
        resolved_quoted = QuotedPromptContext{
            .text = action.quoted_text(),
            .source_label = action.quoted_source().empty() ? "Selection" : action.quoted_source(),
            .language = action.quoted_language(),
        };
      } else if (action.initial_prompt().empty() && clipboard.ipc != nullptr) {
        if (std::optional<EditorVisualSelection> const sel =
                clipboard.ipc->request_visual_selection(trays.active_id().key(),
                                                        trays.active_focused_pane_id());
            sel.has_value() && !sel->text.empty()) {
          std::string label = sel->file;
          if (!label.empty() && sel->start_line > 0) {
            label += ":" + std::to_string(sel->start_line);
            if (sel->end_line > sel->start_line) {
              label += "-" + std::to_string(sel->end_line);
            }
          }
          resolved_quoted = QuotedPromptContext{
              .text = sel->text,
              .source_label = label.empty() ? "Editor selection" : std::move(label),
              .language = sel->filetype,
          };
        }
      }
      if (action.pick_tray()) {
        static_cast<void>(open_tray_selector_for_agent(
            trays, dispatcher, agent, clipboard, *provider, std::move(resolved_quoted), size));
        publish = true;
        redraw = true;
        sources_invalidated = true;
      } else {
        if (!action.target_tray_key().empty() &&
            action.target_tray_key() != trays.active_id().key()) {
          if (switch_to_tray_by_key(trays, action.target_tray_key())) {
            sources_invalidated = true;
            redraw = true;
          }
        }
        if (resolved_quoted.has_value() && action.initial_prompt().empty()) {
          send_open_prompt_composer_event(channels.view, *provider, trays.active_id(),
                                          *resolved_quoted);
        } else {
          std::optional<std::string> prompt =
              action.initial_prompt().empty() ? std::nullopt
                                              : std::optional<std::string>(action.initial_prompt());
          AgentLaunchResult const launched = launch_agent_in_active_tray(
              trays, dispatcher, agent, clipboard, *provider, std::move(prompt), channels);
          sources_invalidated = launched.sources_invalidated || sources_invalidated;
          redraw = launched.redraw || redraw;
        }
        publish = true;
      }
    }
  } else if (kind == "focus") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
      if (clipboard.overlay != nullptr) {
        clipboard.overlay.reset();
        sources_invalidated = true;
      }
      if (agent.overlay != nullptr) {
        agent.overlay.reset();
        sources_invalidated = true;
      }
      FocusOrResumeResult const focused = focus_or_resume_session(*id, trays, agent, channels.view);
      sources_invalidated = focused.sources_invalidated || sources_invalidated;
      publish = true;
      redraw = true;
    }
  } else if (kind == "togglePriority") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      if (agent.runtime.toggle_priority(*id)) {
        reload_agent_overlay_if_open(agent, id);
        publish = true;
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
    }
  } else if (kind == "movePriority") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      AgentPriorityDirection const direction =
          action.direction() == "down" ? AgentPriorityDirection::DOWN : AgentPriorityDirection::UP;
      if (agent.runtime.move_priority(*id, direction)) {
        reload_agent_overlay_if_open(agent, id);
        publish = true;
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
    }
  } else if (kind == "archive") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      std::optional<AgentSessionLocation> location;
      if (AgentSession const* const existing = agent.runtime.find(*id); existing != nullptr) {
        location = existing->location;
      }
      AgentArchiveOutcome const outcome = agent.runtime.request_archive(*id, now);
      if (outcome == AgentArchiveOutcome::ARCHIVED) {
        if (location.has_value()) {
          ArchivePaneTeardownResult const teardown =
              close_or_stop_archived_session_pane(trays, agent, *location);
          if (teardown.closed_pane) {
            sources_invalidated = true;
            redraw = true;
          }
        }
        reload_agent_overlay_if_open(agent);
        redraw = redraw || agent.overlay != nullptr;
        sources_invalidated = sources_invalidated || agent.overlay != nullptr;
      }
      publish = outcome != AgentArchiveOutcome::NOT_FOUND;
    }
  } else if (kind == "confirmArchive") {
    AgentArchiveResolution const resolved =
        agent.runtime.resolve_archive_confirmation(action.confirmed(), now);
    if (resolved.archived) {
      if (resolved.location_to_interrupt.has_value()) {
        ArchivePaneTeardownResult const teardown =
            close_or_stop_archived_session_pane(trays, agent, *resolved.location_to_interrupt);
        if (teardown.closed_pane) {
          sources_invalidated = true;
          redraw = true;
        }
      }
      reload_agent_overlay_if_open(agent);
      redraw = redraw || agent.overlay != nullptr;
      sources_invalidated = sources_invalidated || agent.overlay != nullptr;
    }
    publish = true;
  } else if (kind == "visibility") {
    agent.browser_document_visible = action.visible();
    agent.visible_tray_key = action.tray_key();
    agent.visible_panes.clear();
    for (std::uint64_t const raw_pane : action.panes()) {
      if (std::optional<PaneId> const pane_id = PaneId::from_value(raw_pane); pane_id.has_value()) {
        agent.visible_panes.push_back(*pane_id);
      }
    }
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, clipboard, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, clipboard, true);
  }
  return sources_invalidated;
}

bool route_parent_input_to_active_tray(TrayManager& trays, std::string_view const bytes,
                                       ParentInputDecoder& input_decoder,
                                       ParentCommandDispatcher& command_dispatcher,
                                       AgentContext& agent, ClipboardContext& clipboard,
                                       TerminalSize const size,
                                       std::optional<base::FileDescriptor> const status_descriptor,
                                       bool const browser_pane_view) {
  bool sources_invalidated = false;
  bool status_published = false;
  if (browser_pane_view) {
    if (!command_dispatcher.command_mode()) {
      write_active_surface_input(trays, agent, clipboard, bytes);
    }
  } else {
    for (ParentInputEvent const& event : input_decoder.consume(bytes)) {
      if (LiteralInputEvent const* const literal = std::get_if<LiteralInputEvent>(&event);
          literal != nullptr) {
        if (!command_dispatcher.command_mode()) {
          write_active_surface_input(trays, agent, clipboard, literal->bytes);
        }
        continue;
      }

      ParentInputCommand const& command = std::get<CommandInputEvent>(event).command;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, clipboard, command, size,
                                  status_descriptor, browser_pane_view, status_published) ||
          sources_invalidated;
    }
  }

  redraw_overlay_if_active(trays, command_dispatcher, agent, clipboard, status_descriptor,
                           browser_pane_view, status_published);
  return sources_invalidated;
}

bool forward_parent_input_to_active_tray(
    TrayManager& trays, ParentInputDecoder& input_decoder,
    ParentCommandDispatcher& command_dispatcher, AgentContext& agent, ClipboardContext& clipboard,
    TerminalSize const size, std::optional<base::FileDescriptor> const status_descriptor,
    bool const browser_pane_view) {
  std::array<char, 4096> buffer{};
  ssize_t const read_count = ::read(PARENT_INPUT_DESCRIPTOR.value(), buffer.data(), buffer.size());
  if (read_count <= 0) {
    if (read_count == 0 || errno == EINTR || errno == EIO) {
      return false;
    }
    throw std::runtime_error(std::string("read parent input failed: ") + std::strerror(errno));
  }

  return route_parent_input_to_active_tray(
      trays, std::string_view(buffer.data(), static_cast<std::size_t>(read_count)), input_decoder,
      command_dispatcher, agent, clipboard, size, status_descriptor, browser_pane_view);
}

struct TrayOutputDrawResult {
  bool returned_to_prompt = false;
  bool agent_state_changed = false;
};

TrayOutputDrawResult draw_tray_output(TrayManager& trays, AgentContext& agent,
                                      ClipboardContext const& clipboard,
                                      TrayPaneOutputSource const& source,
                                      std::optional<base::FileDescriptor> const view_descriptor) {
  std::string const tray_key = source.tray_id.key();
  std::uint64_t const before_generation = trays.pane_prompt_generation(tray_key, source.pane_id);
  std::optional<std::string> const output = trays.read_output(source.tray_id, source.pane_id);
  if (!output.has_value()) {
    return {};
  }
  std::uint64_t const after_generation = trays.pane_prompt_generation(tray_key, source.pane_id);
  bool const returned_to_prompt =
      after_generation > before_generation && trays.pane_is_prompt_ready(tray_key, source.pane_id);
  bool agent_state_changed = false;
  if (!output->empty()) {
    AgentSessionTimestamp const now = current_agent_timestamp();
    if (trays.pane_has_foreground_process(tray_key, source.pane_id)) {
      agent.runtime.record_pane_activity(tray_key, source.pane_id, now);
    }
    OscProgramStatusParser& parser = agent.pane_status_parsers[{tray_key, source.pane_id}];
    std::vector<OscProgramStatusEvent> const status_events = parser.feed(*output);
    if (!status_events.empty()) {
      for (OscProgramStatusEvent const& event : status_events) {
        agent_state_changed = agent.runtime.handle_program_status(tray_key, source.pane_id, event,
                                                                  /*pane_visible=*/false, now) ||
                              agent_state_changed;
      }
    }
  }
  TrayOutputDrawResult const draw_result{
      .returned_to_prompt = returned_to_prompt,
      .agent_state_changed = agent_state_changed,
  };
  if (view_descriptor.has_value()) {
    if (!output->empty()) {
      write_all(*view_descriptor, encode_pane_view_frame(PaneViewOutput{
                                      .tray_key = tray_key,
                                      .pane_id = source.pane_id,
                                      .bytes = output.value(),
                                  }));
    }
    if (clipboard.overlay == nullptr && agent.overlay != nullptr &&
        agent_overlay_previews_pane(agent, tray_key, source.pane_id)) {
      maybe_redraw_agent_picker_preview(trays, agent, /*force=*/false);
    } else if (agent.overlay == nullptr && clipboard.overlay == nullptr &&
               trays.active_worktree_management_overlay_previews(source.tray_id)) {
      write_all(PARENT_OUTPUT_DESCRIPTOR,
                trays.active_worktree_management_overlay_redraw_output(true));
    }
    return draw_result;
  }
  if (clipboard.overlay != nullptr) {
    return draw_result;
  }
  if (agent.overlay != nullptr) {
    if (agent_overlay_previews_pane(agent, tray_key, source.pane_id)) {
      maybe_redraw_agent_picker_preview(trays, agent, /*force=*/false);
    }
    return draw_result;
  }
  if (source.tray_id == trays.active_id() &&
      trays.active_worktree_management_overlay() == nullptr) {
    if (trays.active_pane_output_can_passthrough(source.pane_id)) {
      write_all(PARENT_OUTPUT_DESCRIPTOR, output.value());
    } else {
      write_all(PARENT_OUTPUT_DESCRIPTOR, trays.active_redraw_output());
    }
  } else if (trays.active_worktree_management_overlay_previews(source.tray_id)) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, trays.active_worktree_management_overlay_redraw_output());
  }
  return draw_result;
}

void send_pane_snapshot(TrayManager const& trays, base::FileDescriptor const view_descriptor,
                        std::string_view const tray_key, PaneId const pane_id) {
  std::optional<std::string> const snapshot = trays.pane_snapshot(tray_key, pane_id);
  if (!snapshot.has_value()) {
    return;
  }
  write_all(view_descriptor, encode_pane_view_frame(PaneViewOutput{
                                 .tray_key = std::string(tray_key),
                                 .pane_id = pane_id,
                                 .bytes = *snapshot,
                             }));
}

bool read_pane_view_input(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                          AgentContext& agent, ClipboardContext& clipboard,
                          base::FileDescriptor const view_descriptor, std::string& view_buffer,
                          TerminalSize const size,
                          std::optional<base::FileDescriptor> const status_descriptor) {
  std::array<char, 4096> buffer{};
  ssize_t const read_count = ::read(view_descriptor.value(), buffer.data(), buffer.size());
  if (read_count <= 0) {
    return false;
  }
  view_buffer.append(buffer.data(), static_cast<std::size_t>(read_count));
  bool sources_invalidated = false;
  while (true) {
    std::optional<PaneViewMessage> const message = decode_pane_view_frame(view_buffer);
    if (!message.has_value()) {
      return sources_invalidated;
    }
    if (auto const* const resize = std::get_if<PaneViewResize>(&*message); resize != nullptr) {
      std::optional<TerminalSize> const previous_size =
          trays.pane_size(resize->tray_key, resize->pane_id);
      bool const found =
          trays.resize_pane_viewport(resize->tray_key, resize->pane_id, resize->size);
      if (found && previous_size.has_value() && same_size(*previous_size, resize->size)) {
        send_pane_snapshot(trays, view_descriptor, resize->tray_key, resize->pane_id);
      }
    } else if (auto const* const input = std::get_if<PaneViewInput>(&*message); input != nullptr) {
      bool const had_foreground =
          trays.pane_has_foreground_process(input->tray_key, input->pane_id);
      if (trays.write_pane_input(input->tray_key, input->pane_id, input->bytes) && had_foreground) {
        agent.runtime.record_pane_activity(input->tray_key, input->pane_id,
                                           current_agent_timestamp());
      }
    } else if (auto const* const sync = std::get_if<PaneViewSyncRequest>(&*message);
               sync != nullptr) {
      if (sync->tray_key.has_value() && sync->pane_id.has_value()) {
        send_pane_snapshot(trays, view_descriptor, *sync->tray_key, *sync->pane_id);
      } else {
        for (TrayPaneOutputSource const& source : trays.output_sources()) {
          send_pane_snapshot(trays, view_descriptor, source.tray_id.key(), source.pane_id);
        }
        if (agent.overlay != nullptr || clipboard.overlay != nullptr ||
            trays.active_worktree_management_overlay() != nullptr) {
          redraw_active_surface(trays, agent, clipboard, true);
        }
      }
    } else if (auto const* const command = std::get_if<PaneViewCommand>(&*message);
               command != nullptr) {
      bool status_published = false;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, clipboard, command->command,
                                  size, status_descriptor, true, status_published) ||
          sources_invalidated;
      redraw_overlay_if_active(trays, command_dispatcher, agent, clipboard, status_descriptor, true,
                               status_published);
    } else if (auto const* const agent_action = std::get_if<PaneViewAgentAction>(&*message);
               agent_action != nullptr) {
      sources_invalidated =
          handle_agent_browser_action(
              trays, command_dispatcher, agent, clipboard, agent_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const clip_action = std::get_if<PaneViewClipboardAction>(&*message);
               clip_action != nullptr) {
      sources_invalidated =
          handle_clipboard_browser_action(
              trays, command_dispatcher, agent, clipboard, clip_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const search_action = std::get_if<PaneViewFileSearchAction>(&*message);
               search_action != nullptr) {
      sources_invalidated =
          handle_file_search_browser_action(
              trays, command_dispatcher, agent, clipboard, search_action->payload,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const focus = std::get_if<PaneViewFocus>(&*message); focus != nullptr) {
      if (agent.overlay == nullptr && clipboard.overlay == nullptr &&
          trays.active_worktree_management_overlay() == nullptr &&
          !command_dispatcher.pane_close_pending() && !trays.active_pane_selection().has_value() &&
          !trays.active_pane_move_session().has_value() &&
          !agent.runtime.pending_archive_confirmation().has_value() &&
          focus->tray_key == trays.active_id().key() &&
          focus->pane_id != trays.active_focused_pane_id() &&
          trays.focus_active_pane(focus->pane_id)) {
        static_cast<void>(agent.runtime.acknowledge_focused_pane(focus->tray_key, focus->pane_id,
                                                                 current_agent_timestamp()));
        publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
      }
    }
  }
}

void synchronize_active_tray_size_if_changed(
    TrayManager& trays, ParentCommandDispatcher const& command_dispatcher, AgentContext& agent,
    ClipboardContext& clipboard, TerminalSize& last_size,
    std::optional<base::FileDescriptor> const status_descriptor, bool const browser_pane_view) {
  TerminalSize const current_size = terminal_size_from(PARENT_OUTPUT_DESCRIPTOR);
  if (same_size(current_size, last_size)) {
    return;
  }
  trays.resize_active(current_size);
  if (agent.overlay != nullptr) {
    agent.overlay->resize(current_size);
  }
  if (clipboard.overlay != nullptr) {
    clipboard.overlay->resize(current_size);
  }
  publish_parent_status(trays, command_dispatcher, agent, clipboard, status_descriptor);
  redraw_active_surface(trays, agent, clipboard, browser_pane_view);
  last_size = current_size;
}

}  // namespace

int run_workspace_parent() {
  stop_requested = 0;
  std::signal(SIGTERM, handle_stop_signal);
  std::signal(SIGINT, handle_stop_signal);

  if (!configure_terminal_environment()) {
    return 126;
  }

  RawTerminalModeGuard const raw_terminal(PARENT_INPUT_DESCRIPTOR);
  TerminalSize last_size = terminal_size_from(PARENT_OUTPUT_DESCRIPTOR);
  ParentInputDecoder input_decoder;
  std::optional<base::FileDescriptor> const parent_status_descriptor =
      inherited_descriptor_from_environment(PARENT_STATUS_DESCRIPTOR_ENVIRONMENT);
  std::optional<base::FileDescriptor> const parent_view_descriptor =
      inherited_descriptor_from_environment(PARENT_VIEW_DESCRIPTOR_ENVIRONMENT);
  bool const browser_pane_view = parent_view_descriptor.has_value();
  std::string parent_view_buffer;
  std::filesystem::path const parent_executable = current_parent_executable();
  std::filesystem::path const protected_worktree_path =
      std::filesystem::weakly_canonical(std::filesystem::current_path());

  std::unique_ptr<AgentProviderEventChannel> event_channel =
      AgentProviderEventChannel::start(parent_executable);
  std::string const fzf_executable = configured_fzf_executable();
  AgentSessionTimestamp const start_now = current_agent_timestamp();
  AgentContext agent{
      .event_channel = std::move(event_channel),
      .runtime =
          AgentSessionRuntime::load_or_recover(AgentSessionRegistryStore::default_path(),
                                               configured_agent_provider_commands(), start_now),
      .overlay = nullptr,
      .fzf_executable = fzf_executable,
      .browser_document_visible = false,
      .visible_tray_key = {},
      .visible_panes = {},
      .pane_status_parsers = {},
      .pending_kills = {},
      .pending_delayed_writes = {},
      .pending_pane_pastes = {},
      .last_maintenance_at = start_now,
      .pending_tray_launch = std::nullopt,
      .pending_existing_session_quote = std::nullopt,
      .last_preview_redraw_at = {},
      .preview_redraw_dirty = false,
  };
  std::unique_ptr<WorkspaceIpcChannel> ipc_channel = WorkspaceIpcChannel::start();
  std::optional<EditorIntegrationPaths> const editor_scripts = ensure_editor_integration_scripts();
  std::vector<std::string> shell_env{
      "MOE_AGENT_EVENT_SOCKET=" + agent.event_channel->socket_path().string(),
      "MOE_AGENT_HOOK_FORWARDER=" + parent_executable.string(),
      "MOE_WORKSPACE_SOCKET=" + ipc_channel->socket_path().string(),
      "MOE_WORKSPACE_HELPER=" + parent_executable.string(),
      "AGY_CLI_OSC7501=on",
  };
  if (editor_scripts.has_value()) {
    shell_env.push_back("MOE_NVIM_INTEGRATION=" + editor_scripts->nvim_script.string());
    shell_env.push_back("MOE_VIM_INTEGRATION=" + editor_scripts->vim_script.string());
  }
  ClipboardContext clipboard{
      .manager = ClipboardManager::load_or_recover(ClipboardStore::default_directory()),
      .overlay = nullptr,
      .ipc = std::move(ipc_channel),
      .file_search = {},
      .parent_executable = parent_executable,
      .fzf_executable = fzf_executable,
  };

  std::unique_ptr<TrayManager> trays = TrayManager::start(TrayConfig{
      .command = interactive_shell_command(configured_login_shell()),
      .working_directory = configured_home_directory(),
      .initial_size = last_size,
      .estimate_layout_sizes = !parent_view_descriptor.has_value(),
      .shell_environment = std::move(shell_env),
  });
  ParentCommandDispatcher command_dispatcher(
      *trays, ParentCommandDispatcherConfig{
                  .parent_executable = parent_executable,
                  .protected_worktree_path = protected_worktree_path,
                  .worktree_registry_path = WorktreeRegistryStore::default_registry_path(),
                  .git_executable = configured_git_executable(),
                  .fzf_executable = fzf_executable,
                  .confirm_last_pane_close = browser_pane_view,
              });
  publish_parent_status(*trays, command_dispatcher, agent, clipboard, parent_status_descriptor);

  while (stop_requested == 0) {
    process_pending_kills(*trays, agent);
    process_pending_pane_pastes(*trays, agent);
    process_pending_delayed_writes(*trays, agent);
    if (agent.preview_redraw_dirty && clipboard.overlay == nullptr) {
      maybe_redraw_agent_picker_preview(*trays, agent, /*force=*/false);
    }

    if (trays->destroy_exited_trays()) {
      static_cast<void>(reconcile_closed_or_missing_panes(*trays, agent));
      publish_parent_status(*trays, command_dispatcher, agent, clipboard, parent_status_descriptor);
      redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
    }

    AgentSessionTimestamp const loop_now = current_agent_timestamp();
    if (loop_now.milliseconds_since_epoch() -
            agent.last_maintenance_at.milliseconds_since_epoch() >=
        MAINTENANCE_INTERVAL_MS) {
      agent.last_maintenance_at = loop_now;
      std::size_t const maintained = agent.runtime.run_periodic_maintenance(loop_now);
      if (maintained > 0U) {
        reload_agent_overlay_if_open(agent);
      }
      bool external_clipboard_changed = false;
      if (clipboard.manager.reload_if_changed()) {
        external_clipboard_changed = true;
        if (std::optional<ClipboardEntry> const top = clipboard.manager.latest(); top.has_value()) {
          broadcast_clipboard_change(clipboard, parent_view_descriptor, *top,
                                     {.source_label = "external", .sync_browser = true});
        }
        if (clipboard.overlay != nullptr) {
          ClipboardView const view = clipboard.overlay->view();
          clipboard.overlay->reload(view,
                                    build_clipboard_picker_rows(clipboard.manager, view,
                                                                current_clipboard_timestamp_ms()),
                                    std::nullopt, clipboard_preview_command(clipboard));
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
        }
      }
      if (maintained > 0U || external_clipboard_changed ||
          !agent.runtime.ordered_active_sessions().empty()) {
        publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                              parent_status_descriptor);
      }
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, clipboard, last_size,
                                            parent_status_descriptor, browser_pane_view);

    if (clipboard.file_search.open && !clipboard.file_search.folder_override.has_value() &&
        clipboard.file_search.last_tray_key != trays->active_id().key()) {
      trigger_file_search(*trays, clipboard.file_search);
      publish_parent_status(*trays, command_dispatcher, agent, clipboard, parent_status_descriptor);
    }

    std::vector<base::FileDescriptor> const agent_event_descriptors =
        agent.event_channel->poll_descriptors();
    std::vector<base::FileDescriptor> const ipc_descriptors =
        clipboard.ipc != nullptr ? clipboard.ipc->poll_descriptors()
                                 : std::vector<base::FileDescriptor>{};
    base::FileDescriptor const file_search_notify_fd =
        clipboard.file_search.runner.notification_descriptor();
    std::optional<base::FileDescriptor> const agent_overlay_fd =
        agent.overlay != nullptr ? agent.overlay->process_file_descriptor() : std::nullopt;
    std::optional<base::FileDescriptor> const clipboard_overlay_fd =
        clipboard.overlay != nullptr ? clipboard.overlay->process_file_descriptor() : std::nullopt;
    std::vector<TrayOutputSource> overlay_sources =
        trays->worktree_management_overlay_output_sources();
    std::vector<TrayPaneOutputSource> output_sources = trays->output_sources();
    std::vector<pollfd> descriptors;
    descriptors.reserve(agent_event_descriptors.size() + ipc_descriptors.size() +
                        overlay_sources.size() + output_sources.size() + 5U);
    descriptors.push_back(readable_descriptor(PARENT_INPUT_DESCRIPTOR));
    std::optional<std::size_t> view_descriptor_index;
    if (parent_view_descriptor.has_value()) {
      view_descriptor_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*parent_view_descriptor));
    }
    std::size_t const file_search_notify_index = descriptors.size();
    descriptors.push_back(readable_descriptor(file_search_notify_fd));
    std::size_t const agent_event_start = descriptors.size();
    for (base::FileDescriptor const fd : agent_event_descriptors) {
      descriptors.push_back(readable_descriptor(fd));
    }
    std::size_t const ipc_event_start = descriptors.size();
    for (base::FileDescriptor const fd : ipc_descriptors) {
      descriptors.push_back(readable_descriptor(fd));
    }
    std::optional<std::size_t> agent_overlay_index;
    if (agent_overlay_fd.has_value()) {
      agent_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*agent_overlay_fd));
    }
    std::optional<std::size_t> clipboard_overlay_index;
    if (clipboard_overlay_fd.has_value()) {
      clipboard_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*clipboard_overlay_fd));
    }
    std::size_t const overlay_descriptor_start = descriptors.size();
    for (TrayOutputSource const& source : overlay_sources) {
      descriptors.push_back(readable_descriptor(source.file_descriptor));
    }
    std::size_t const tray_descriptor_start = descriptors.size();
    for (TrayPaneOutputSource const& source : output_sources) {
      descriptors.push_back(readable_descriptor(source.file_descriptor));
    }

    int poll_timeout = POLL_TIMEOUT_MILLISECONDS;
    if (!agent.pending_pane_pastes.empty()) {
      poll_timeout = 10;
    } else if (!agent.pending_delayed_writes.empty()) {
      poll_timeout = 20;
    } else if (agent.preview_redraw_dirty && agent.overlay != nullptr) {
      poll_timeout = 50;
    }
    int const result =
        poll(descriptors.data(), static_cast<nfds_t>(descriptors.size()), poll_timeout);
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw std::runtime_error(std::string("poll workspace parent failed: ") +
                               std::strerror(errno));
    }
    if (result == 0) {
      continue;
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, clipboard, last_size,
                                            parent_status_descriptor, browser_pane_view);

    if ((descriptors[file_search_notify_index].revents & POLLIN) != 0) {
      if (std::optional<FileSearchResponse> resp =
              clipboard.file_search.runner.take_completed_response();
          resp.has_value() && resp->search_id == clipboard.file_search.latest_search_id) {
        clipboard.file_search.searching = false;
        clipboard.file_search.error = resp->error;
        send_file_search_results_event(parent_view_descriptor, *resp);
        clipboard.file_search.last_response = std::move(*resp);
        publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                              parent_status_descriptor);
      }
    }

    // Drain any incoming provider hook events from the Unix domain socket.
    bool agent_event_ready = false;
    for (std::size_t index = 0U; index < agent_event_descriptors.size(); ++index) {
      if ((descriptors[agent_event_start + index].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        agent_event_ready = true;
        break;
      }
    }
    if (agent_event_ready) {
      if (drain_agent_provider_events(*trays, agent)) {
        reload_agent_overlay_if_open(agent);
        publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
        }
      }
    }

    bool ipc_ready = false;
    for (std::size_t index = 0U; index < ipc_descriptors.size(); ++index) {
      if ((descriptors[ipc_event_start + index].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        ipc_ready = true;
        break;
      }
    }
    if (ipc_ready && clipboard.ipc != nullptr) {
      bool clipboard_updated = false;
      clipboard.ipc->process_readable(WorkspaceIpcCallbacks{
          .on_clipboard_copy =
              [&](std::string_view const text, std::string_view const source_str,
                  std::optional<EditorPaneIdentity> const& sender) {
                ClipboardPushResult const pushed = clipboard.manager.push(
                    text, parse_clipboard_source(source_str), current_clipboard_timestamp_ms());
                if (pushed.accepted && pushed.entry.has_value()) {
                  clipboard.manager.set_notice(
                      "Copied " + format_clipboard_byte_size(pushed.entry->metadata.byte_size));
                  broadcast_clipboard_change(
                      clipboard, parent_view_descriptor, *pushed.entry,
                      {.source_label = "editor", .sync_browser = true, .exclude_editor = sender});
                  clipboard_updated = true;
                  return true;
                }
                return false;
              },
          .on_clipboard_paste = [&]() -> std::optional<std::string> {
            clipboard.manager.reload_if_changed();
            std::optional<ClipboardEntry> const top = clipboard.manager.latest();
            if (!top.has_value()) {
              return std::nullopt;
            }
            return top->text;
          },
          .on_editor_registered =
              [&](EditorPaneIdentity const& editor) {
                clipboard.manager.reload_if_changed();
                if (std::optional<ClipboardEntry> const top = clipboard.manager.latest();
                    top.has_value()) {
                  clipboard.ipc->send_clipboard_update(editor, top->text);
                }
              },
      });
      if (clipboard_updated) {
        if (clipboard.overlay != nullptr) {
          ClipboardView const view = clipboard.overlay->view();
          clipboard.overlay->reload(view,
                                    build_clipboard_picker_rows(clipboard.manager, view,
                                                                current_clipboard_timestamp_ms()),
                                    std::nullopt, clipboard_preview_command(clipboard));
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
        }
        publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                              parent_status_descriptor);
      }
    }

    if (view_descriptor_index.has_value() &&
        (descriptors[*view_descriptor_index].revents & POLLIN) != 0) {
      if (!parent_view_descriptor.has_value()) {
        throw std::logic_error("pane view poll index has no descriptor");
      }
      if (read_pane_view_input(*trays, command_dispatcher, agent, clipboard,
                               parent_view_descriptor.value(), parent_view_buffer, last_size,
                               parent_status_descriptor)) {
        continue;
      }
    }

    if ((descriptors[0].revents & POLLIN) != 0) {
      if (forward_parent_input_to_active_tray(*trays, input_decoder, command_dispatcher, agent,
                                              clipboard, last_size, parent_status_descriptor,
                                              browser_pane_view)) {
        continue;
      }
    }

    if (clipboard.overlay != nullptr && clipboard_overlay_index.has_value() &&
        clipboard_overlay_fd.has_value()) {
      std::optional<base::FileDescriptor> const current_overlay_fd =
          clipboard.overlay->process_file_descriptor();
      if (current_overlay_fd.has_value() &&
          current_overlay_fd->value() == clipboard_overlay_fd->value()) {
        pollfd const& descriptor = descriptors[*clipboard_overlay_index];
        bool changed = false;
        if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          changed = clipboard.overlay->read_process_output();
        }
        changed = clipboard.overlay->refresh_process_state() || changed;
        if (clipboard.overlay->finished()) {
          std::optional<ClipboardEntryId> const selected = clipboard.overlay->selected_entry_id();
          clipboard.overlay.reset();
          if (selected.has_value()) {
            if (std::optional<ClipboardEntry> const promoted =
                    clipboard.manager.promote(*selected, current_clipboard_timestamp_ms());
                promoted.has_value()) {
              broadcast_clipboard_change(clipboard, parent_view_descriptor, *promoted,
                                         {.source_label = "promote", .sync_browser = true});
              std::string const tray_key = trays->active_id().key();
              PaneId const pane_id = trays->active_focused_pane_id();
              static_cast<void>(enqueue_pane_paste(
                  *trays, agent,
                  PanePasteRequest{
                      .tray_key = tray_key, .pane_id = pane_id, .text = promoted->text}));
              if (trays->pane_has_foreground_process(tray_key, pane_id)) {
                agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
              }
            }
          }
          publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
          continue;
        }
        if (changed) {
          write_all(PARENT_OUTPUT_DESCRIPTOR, clipboard.overlay->redraw_output());
        }
      }
    }

    if (agent.overlay != nullptr && agent_overlay_index.has_value() &&
        agent_overlay_fd.has_value()) {
      std::optional<base::FileDescriptor> const current_overlay_fd =
          agent.overlay->process_file_descriptor();
      if (current_overlay_fd.has_value() &&
          current_overlay_fd->value() == agent_overlay_fd->value()) {
        pollfd const& descriptor = descriptors[*agent_overlay_index];
        std::optional<AgentSessionId> const previous_highlighted =
            agent.overlay->highlighted_session_id();
        bool changed = false;
        if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          changed = agent.overlay->read_process_output();
        }
        changed = agent.overlay->refresh_process_state() || changed;
        if (agent.overlay->finished()) {
          std::optional<AgentSessionId> const selected = agent.overlay->selected_session_id();
          std::optional<QuotedPromptContext> pending_quote =
              std::move(agent.pending_existing_session_quote);
          agent.pending_existing_session_quote.reset();
          agent.overlay.reset();
          agent.preview_redraw_dirty = false;
          if (selected.has_value()) {
            AgentSession const* const before = agent.runtime.find(*selected);
            bool const will_resume =
                before != nullptr &&
                (before->state == AgentSessionState::ARCHIVED ||
                 (before->state == AgentSessionState::NEEDS_ACTION &&
                  before->needs_action_reason == AgentNeedsActionReason::INTERRUPTED) ||
                 !trays->has_pane(before->location.tray_key, before->location.pane_id));
            static_cast<void>(
                focus_or_resume_session(*selected, *trays, agent, parent_view_descriptor));
            if (pending_quote.has_value()) {
              if (AgentSession const* const target = agent.runtime.find(*selected);
                  target != nullptr && target->state != AgentSessionState::ARCHIVED &&
                  trays->has_pane(target->location.tray_key, target->location.pane_id)) {
                send_open_existing_session_composer_event(parent_view_descriptor, *target,
                                                          *pending_quote, will_resume);
              }
            }
          }
          publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
          continue;
        }
        if (changed) {
          if (agent.overlay->highlighted_session_id() != previous_highlighted) {
            maybe_redraw_agent_picker_preview(*trays, agent, /*force=*/true);
          } else {
            write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
          }
        }
      }
    }

    for (std::size_t index = 0; index < overlay_sources.size(); ++index) {
      WorktreeManagementOverlay* const overlay =
          trays->worktree_management_overlay(overlay_sources[index].tray_id);
      if (overlay == nullptr) {
        continue;
      }
      std::optional<base::FileDescriptor> const current_descriptor =
          overlay->process_file_descriptor();
      if (!current_descriptor.has_value() ||
          current_descriptor->value() != overlay_sources[index].file_descriptor.value()) {
        continue;
      }

      pollfd const& descriptor = descriptors[overlay_descriptor_start + index];
      bool changed = false;
      if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        changed = overlay->read_process_output();
      }
      changed = overlay->refresh_process_state() || changed;
      std::optional<TrayId> const tray_to_open = overlay->take_tray_to_open();
      if (tray_to_open.has_value()) {
        TrayId const source_tray = overlay_sources[index].tray_id;
        std::string const before_tray_key = trays->active_id().key();
        PaneId const before_focused_pane = trays->active_focused_pane_id();
        trays->clear_worktree_management_overlay(source_tray);
        try {
          if (tray_to_open->kind() == TrayIdKind::ANONYMOUS) {
            static_cast<void>(trays->switch_to(tray_to_open->anonymous_number()));
          } else {
            static_cast<void>(trays->switch_to_worktree(tray_to_open->worktree_root()));
          }
          std::string const after_tray_key = trays->active_id().key();
          PaneId const after_focused_pane = trays->active_focused_pane_id();
          if (after_tray_key != before_tray_key || after_focused_pane != before_focused_pane) {
            static_cast<void>(agent.runtime.acknowledge_focused_pane(
                after_tray_key, after_focused_pane, current_agent_timestamp()));
          }
          if (agent.pending_tray_launch.has_value()) {
            PendingTrayAgentLaunch const pending = std::move(*agent.pending_tray_launch);
            agent.pending_tray_launch.reset();
            if (pending.quoted.has_value()) {
              send_open_prompt_composer_event(parent_view_descriptor, pending.provider,
                                              trays->active_id(), *pending.quoted);
            } else {
              static_cast<void>(launch_agent_in_active_tray(
                  *trays, command_dispatcher, agent, clipboard, pending.provider, std::nullopt,
                  ParentChannels{.status = parent_status_descriptor,
                                 .view = parent_view_descriptor}));
            }
          }
          publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
        } catch (std::exception const& error) {
          write_all(PARENT_OUTPUT_DESCRIPTOR,
                    "\r\nWorktree switch failed: " + std::string(error.what()) + "\r\n");
        }
        continue;
      }
      if (changed && overlay_sources[index].tray_id == trays->active_id()) {
        publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                              parent_status_descriptor);
        if (overlay->take_full_redraw_request()) {
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
        } else if (agent.overlay == nullptr && clipboard.overlay == nullptr) {
          write_all(PARENT_OUTPUT_DESCRIPTOR,
                    trays->active_worktree_management_overlay_redraw_output(true));
        }
      }
    }

    std::vector<std::pair<std::string, PaneId>> panes_returned_to_prompt;
    bool any_pane_agent_state_changed = false;
    for (std::size_t index = 0; index < output_sources.size(); ++index) {
      pollfd const& descriptor = descriptors[tray_descriptor_start + index];
      if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        TrayOutputDrawResult const draw_result = draw_tray_output(
            *trays, agent, clipboard, output_sources[index], parent_view_descriptor);
        if (draw_result.returned_to_prompt) {
          panes_returned_to_prompt.emplace_back(output_sources[index].tray_id.key(),
                                                output_sources[index].pane_id);
        }
        any_pane_agent_state_changed =
            any_pane_agent_state_changed || draw_result.agent_state_changed;
      }
    }
    if (!panes_returned_to_prompt.empty() || any_pane_agent_state_changed) {
      // Drain any hook events emitted right before the foreground process exited so clean
      // Stop/SessionEnd completions take precedence over unexpected-exit reconciliation.
      bool any_changed = any_pane_agent_state_changed;
      if (!panes_returned_to_prompt.empty()) {
        any_changed = drain_agent_provider_events(*trays, agent) || any_changed;
        AgentSessionTimestamp const reconcile_now = current_agent_timestamp();
        for (auto const& [tray_key, pane_id] : panes_returned_to_prompt) {
          any_changed =
              agent.runtime.reconcile_pane_returned_to_prompt(tray_key, pane_id, reconcile_now) ||
              any_changed;
        }
      }
      if (any_changed) {
        reload_agent_overlay_if_open(agent);
        publish_parent_status(*trays, command_dispatcher, agent, clipboard,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, clipboard, browser_pane_view);
        }
      }
    }
  }

  return 0;
}

int run_workspace_parent_command(std::span<char*> const arguments) {
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--forward-agent-hook-event") {
    return run_agent_provider_event_forwarder();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--register-worktree-repository") {
    return run_worktree_repository_registration_command(
        arguments, {.standard_output = std::cout, .error_output = std::cerr});
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--provision-worktree") {
    return run_worktree_provision_command(
        arguments, {.standard_output = std::cout, .error_output = std::cerr});
  }
  if (arguments.size() == 4 && std::string_view(arguments[1]) == "--clipboard-preview") {
    return run_clipboard_preview_command(arguments[2], arguments[3]);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--clipboard-copy") {
    return run_clipboard_copy_command();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--clipboard-paste") {
    return run_clipboard_paste_command();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--editor-bridge") {
    return run_editor_bridge_command();
  }
  if (arguments.size() != 1) {
    std::cerr << "usage: workspace_parent\n";
    return 2;
  }
  return run_workspace_parent();
}

int exec_configured_login_shell() {
  if (!configure_terminal_environment()) {
    return 126;
  }

  std::vector<std::string> const command = interactive_shell_command(configured_login_shell());

  std::vector<char*> argv;
  argv.reserve(command.size() + 1);
  for (std::string const& part : command) {
    argv.push_back(const_cast<char*>(part.c_str()));
  }
  argv.push_back(nullptr);

  execvp(argv[0], argv.data());
  std::cerr << "workspace_parent: failed to exec " << command.front() << ": "
            << std::strerror(errno) << '\n';
  return 127;
}

}  // namespace moe::parent
