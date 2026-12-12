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
#include "src/parent/agent/agent_picker_preview.h"
#include "src/parent/agent/agent_provider_event_channel.h"
#include "src/parent/agent/agent_provider_event_forwarder.h"
#include "src/parent/agent/agent_provider_event_router.h"
#include "src/parent/agent/agent_resume_command.h"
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
#include "src/parent/overlay/text_editor_overlay.h"
#include "src/parent/pane/pane_geometry.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/runtime/parent_command_dispatcher_config.h"
#include "src/parent/runtime/raw_terminal_mode_guard.h"
#include "src/parent/search/file_search_runner.h"
#include "src/parent/search/file_search_wire.pb.h"
#include "src/parent/search/selection_search_history.h"
#include "src/parent/shell/shell_configuration.h"
#include "src/parent/status/parent_status.h"
#include "src/parent/status/parent_status_serializer.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/parent/view/ui_event_wire.pb.h"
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
constexpr std::chrono::milliseconds AGENT_PROCESS_POLL_INTERVAL{500};
constexpr std::chrono::milliseconds CLIPBOARD_SYNC_POLL_INTERVAL{1500};
constexpr std::chrono::milliseconds PASTE_STALL_TIMEOUT{5000};
constexpr std::size_t MAX_QUEUED_PASTE_BYTES_PER_PANE =
    static_cast<std::size_t>(20U) * 1024U * 1024U;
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
  std::filesystem::path parent_executable;
  std::string fzf_executable;
};

struct WorkspaceServices {
  ClipboardContext clipboard;
  FileSearchContext file_search;
  std::unique_ptr<WorkspaceIpcChannel> ipc;
  std::optional<EditorIntegrationPaths> editor_scripts;
  std::unique_ptr<TextEditorOverlay> search_editor_overlay;
  SelectionSearchHistory search_history;
  std::unique_ptr<PathPickerOverlay> search_history_overlay;
  std::vector<std::string> search_history_overlay_queries;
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
  std::chrono::steady_clock::time_point last_progress_at;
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

std::string selection_search_preview_command(WorkspaceServices const& services) {
  return shell_quote_single(services.clipboard.parent_executable.string()) +
         " --selection-search-preview " +
         shell_quote_single(services.search_history.store_path().string()) + " {1}";
}

std::vector<std::filesystem::path> build_selection_search_history_rows(
    std::vector<std::string> const& queries) {
  std::vector<std::filesystem::path> rows;
  rows.reserve(queries.size());
  for (std::size_t index = 0U; index < queries.size(); ++index) {
    std::string display;
    display.reserve(std::min<std::size_t>(queries[index].size(), 160U));
    for (char const c : queries[index]) {
      if (c == '\n') {
        display.append(" / ");
      } else if (c == '\t') {
        display.push_back(' ');
      } else if (static_cast<unsigned char>(c) >= 0x20U) {
        display.push_back(c);
      }
      if (display.size() >= 140U) {
        display.append("...");
        break;
      }
    }
    rows.emplace_back(std::to_string(index) + "\t" + display);
  }
  return rows;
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
                                      WorkspaceServices const& services) {
  if (services.search_editor_overlay != nullptr) {
    return ParentOverlayKind::SEARCH_EDITOR;
  }
  if (services.search_history_overlay != nullptr) {
    return ParentOverlayKind::SEARCH_HISTORY;
  }
  if (services.clipboard.overlay != nullptr) {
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

void send_ui_proto_event(std::optional<base::FileDescriptor> const view_descriptor,
                         google::protobuf::Message const& message) {
  if (!view_descriptor.has_value()) {
    return;
  }
  google::protobuf::json::PrintOptions options;
  options.always_print_fields_with_no_presence = true;
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(message, &json, options).ok()) {
    return;
  }
  send_ui_event(view_descriptor, json);
}

void send_open_prompt_composer_event(std::optional<base::FileDescriptor> const view_descriptor,
                                     AgentProvider const provider, TrayId const& tray_id,
                                     QuotedPromptContext const& quoted) {
  view_wire::PromptComposerEvent message;
  message.set_event("openPromptComposer");
  message.set_mode("newAgent");
  message.set_provider(std::string(agent_provider_wire_name(provider)));
  message.set_tray_key(tray_id.key());
  message.set_tray_label(tray_id.label());
  message.set_text(quoted.text);
  message.set_source_label(quoted.source_label);
  message.set_language(quoted.language);
  send_ui_proto_event(view_descriptor, message);
}

void send_open_existing_session_composer_event(
    std::optional<base::FileDescriptor> const view_descriptor, AgentSession const& session,
    QuotedPromptContext const& quoted, bool const resuming = false) {
  view_wire::PromptComposerEvent message;
  message.set_event("openPromptComposer");
  message.set_mode("existingSession");
  message.set_session_id(session.id.value());
  message.set_provider(std::string(agent_provider_wire_name(session.provider)));
  message.set_provider_label(std::string(agent_provider_display_name(session.provider)));
  message.set_tray_key(session.location.tray_key);
  message.set_tray_label(session.location.tray_label);
  message.set_pane_id(std::to_string(session.location.pane_id.value()));
  message.set_text(quoted.text);
  message.set_source_label(quoted.source_label);
  message.set_language(quoted.language);
  message.set_resuming(resuming);
  send_ui_proto_event(view_descriptor, message);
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
  view_wire::FileSearchResultsEvent message;
  message.set_event("fileSearchResults");
  message.set_search_id(resp.search_id);
  message.set_root_directory(resp.root_directory);
  message.set_total_matches(static_cast<std::uint32_t>(resp.total_matches));
  message.set_truncated(resp.truncated);
  if (resp.error.has_value()) {
    message.set_error(*resp.error);
  }
  for (FileSearchItem const& item : resp.items) {
    view_wire::FileSearchItemEvent* const entry = message.add_items();
    entry->set_relative_path(item.relative_path);
    entry->set_absolute_path(item.absolute_path);
    entry->set_match_count(item.match_count);
    entry->set_first_line(item.first_line);
    entry->set_first_snippet(item.first_snippet);
  }
  send_ui_proto_event(view_descriptor, message);
}

void send_file_search_preview_event(std::optional<base::FileDescriptor> const view_descriptor,
                                    std::uint64_t const preview_id,
                                    FilePreviewResponse const& preview) {
  view_wire::FileSearchPreviewEvent message;
  message.set_event("fileSearchPreview");
  message.set_preview_id(preview_id);
  message.set_path(preview.path);
  message.set_start_line(preview.start_line);
  message.set_highlight_line(preview.highlight_line);
  if (preview.error.has_value()) {
    message.set_error(*preview.error);
  }
  for (std::string const& line : preview.lines) {
    message.add_lines(line);
  }
  send_ui_proto_event(view_descriptor, message);
}

void send_selection_search_paste_event(std::optional<base::FileDescriptor> const view_descriptor,
                                       std::string_view text) {
  constexpr std::size_t MAX_SELECTION_SEARCH_PASTE_BYTES = 4096U;
  if (text.size() > MAX_SELECTION_SEARCH_PASTE_BYTES) {
    std::size_t limit = MAX_SELECTION_SEARCH_PASTE_BYTES;
    while (limit > 0U && (static_cast<unsigned char>(text[limit]) & 0xC0U) == 0x80U) {
      --limit;
    }
    text = text.substr(0U, limit);
  }
  view_wire::SelectionSearchPasteEvent message;
  message.set_event("selectionSearchPaste");
  message.set_text(std::string(text));
  send_ui_proto_event(view_descriptor, message);
}

void send_selection_search_edit_result_event(
    std::optional<base::FileDescriptor> const view_descriptor,
    std::optional<std::string> const& edited_text) {
  view_wire::SelectionSearchEditResultEvent message;
  message.set_event("selectionSearchEditResult");
  message.set_applied(edited_text.has_value());
  if (edited_text.has_value()) {
    message.set_text(*edited_text);
  }
  send_ui_proto_event(view_descriptor, message);
}

void send_selection_search_history_event(std::optional<base::FileDescriptor> const view_descriptor,
                                         std::vector<std::string> const& entries) {
  view_wire::SelectionSearchHistoryEvent message;
  message.set_event("selectionSearchHistory");
  for (std::string const& entry : entries) {
    message.add_entries(entry);
  }
  send_ui_proto_event(view_descriptor, message);
}

void send_selection_search_history_picked_event(
    std::optional<base::FileDescriptor> const view_descriptor, std::string_view const text) {
  view_wire::SelectionSearchHistoryPickedEvent message;
  message.set_event("selectionSearchHistoryPicked");
  message.set_text(std::string(text));
  send_ui_proto_event(view_descriptor, message);
}

void write_bracketed_paste_to_overlay(TextEditorOverlay& overlay, std::string_view const text) {
  if (!overlay.bracketed_paste_enabled()) {
    overlay.write_input(text);
    return;
  }
  constexpr std::string_view END_SEQUENCE = "\x1b[201~";
  std::string payload("\x1b[200~");
  payload.reserve(text.size() + 12U);
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t const found = text.find(END_SEQUENCE, pos);
    if (found == std::string_view::npos) {
      payload.append(text.substr(pos));
      break;
    }
    payload.append(text.substr(pos, found - pos));
    pos = found + END_SEQUENCE.size();
  }
  payload.append(END_SEQUENCE);
  overlay.write_input(payload);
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

std::optional<std::string> resolve_executable_in_path_or_defaults(std::string_view const name) {
  if (char const* const path_env = std::getenv("PATH"); path_env != nullptr) {
    std::string_view remaining(path_env);
    while (!remaining.empty()) {
      std::size_t const colon = remaining.find(':');
      std::string_view const dir =
          colon == std::string_view::npos ? remaining : remaining.substr(0U, colon);
      if (!dir.empty()) {
        std::filesystem::path const candidate = std::filesystem::path(dir) / name;
        if (::access(candidate.c_str(), X_OK) == 0) {
          return candidate.string();
        }
      }
      if (colon == std::string_view::npos) {
        break;
      }
      remaining.remove_prefix(colon + 1U);
    }
  }
  constexpr std::array<std::string_view, 4> FALLBACK_DIRS = {
      "/run/current-system/sw/bin",
      "/usr/local/bin",
      "/usr/bin",
      "/bin",
  };
  for (std::string_view const dir : FALLBACK_DIRS) {
    std::filesystem::path const candidate = std::filesystem::path(dir) / name;
    if (::access(candidate.c_str(), X_OK) == 0) {
      return candidate.string();
    }
  }
  return std::nullopt;
}

std::string configured_editor_executable() {
  if (char const* const env = std::getenv("MOE_EDITOR_COMMAND"); env != nullptr && env[0] != '\0') {
    return env;
  }
  if (std::optional<std::string> resolved = resolve_executable_in_path_or_defaults("nvim");
      resolved.has_value()) {
    return *resolved;
  }
  if (std::optional<std::string> resolved = resolve_executable_in_path_or_defaults("vim");
      resolved.has_value()) {
    return *resolved;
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

void broadcast_clipboard_change(WorkspaceServices& services,
                                std::optional<base::FileDescriptor> const view_descriptor,
                                ClipboardEntry const& entry,
                                ClipboardBroadcastOptions const& options) {
  if (options.sync_browser) {
    send_clipboard_sync(view_descriptor, entry, options.source_label);
  }
  if (services.ipc != nullptr) {
    if (entry.text.size() > MAX_EDITOR_CLIPBOARD_PUSH_BYTES) {
      services.clipboard.manager.set_notice("Clipboard updated (" +
                                            format_clipboard_byte_size(entry.metadata.byte_size) +
                                            "; use Esc+P or \"+p in Vim)");
    } else {
      services.ipc->broadcast_clipboard_update(entry.text, options.exclude_editor);
    }
  }
}

void publish_parent_status(TrayManager const& trays, ParentCommandDispatcher const& dispatcher,
                           AgentContext const& agent, WorkspaceServices const& services,
                           std::optional<base::FileDescriptor> const status_descriptor) {
  if (!status_descriptor.has_value()) {
    return;
  }

  ClipboardContext const& clipboard = services.clipboard;
  WorktreeManagementOverlay const* const worktree_overlay =
      (agent.overlay == nullptr && clipboard.overlay == nullptr &&
       services.search_editor_overlay == nullptr && services.search_history_overlay == nullptr)
          ? trays.active_worktree_management_overlay()
          : nullptr;
  std::optional<int> overlay_start_row;
  if (services.search_history_overlay != nullptr) {
    overlay_start_row = services.search_history_overlay->available_region_above().rows;
  } else if (clipboard.overlay != nullptr) {
    overlay_start_row = clipboard.overlay->opaque_region_start_row();
  } else if (agent.overlay != nullptr) {
    overlay_start_row = agent.overlay->available_region_above().rows;
  } else if (worktree_overlay != nullptr) {
    overlay_start_row = worktree_overlay->opaque_region_start_row();
  }
  ParentStatus const status{
      .command_mode = dispatcher.command_mode(),
      .active_tray = trays.active_id(),
      .overlay = active_overlay_kind(trays, agent, services),
      .worktree_overlay_start_row = overlay_start_row,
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
      .file_search = build_file_search_status(trays, services.file_search),
  };

  TrayId displayed_tray_id = trays.active_id();
  PaneLayout const* displayed_layout = &trays.active_pane_layout();
  PaneId displayed_focused_pane = trays.active_focused_pane_id();
  bool displayed_maximized = trays.active_focused_pane_is_maximized();
  bool using_active_tray_decorations = true;

  if (services.search_editor_overlay == nullptr && services.search_history_overlay == nullptr &&
      clipboard.overlay == nullptr) {
    if (agent.overlay != nullptr) {
      if (std::optional<AgentSessionId> const highlighted = agent.overlay->highlighted_session_id();
          highlighted.has_value()) {
        AgentSession const* const session = agent.runtime.find(*highlighted);
        if (session != nullptr && session->state != AgentSessionState::ARCHIVED &&
            session->state != AgentSessionState::CLOSED &&
            trays.has_pane(session->location.tray_key, session->location.pane_id)) {
          if (std::optional<TrayPaneViewState> const target =
                  trays.pane_view_state(session->location.tray_key);
              target.has_value() && target->layout != nullptr) {
            displayed_tray_id = target->tray_id;
            displayed_layout = target->layout;
            displayed_focused_pane = session->location.pane_id;
            displayed_maximized = target->maximized;
            using_active_tray_decorations =
                displayed_tray_id == trays.active_id() &&
                displayed_focused_pane == trays.active_focused_pane_id();
          }
        }
      }
    } else if (worktree_overlay != nullptr) {
      if (std::optional<TrayPreviewRequest> const preview = worktree_overlay->preview_request();
          preview.has_value()) {
        if (std::optional<TrayPaneViewState> const target = trays.pane_view_state(preview->tray_id);
            target.has_value() && target->layout != nullptr) {
          displayed_tray_id = target->tray_id;
          displayed_layout = target->layout;
          displayed_focused_pane = target->focused_pane;
          displayed_maximized = target->maximized;
          using_active_tray_decorations = displayed_tray_id == trays.active_id();
        }
      }
    }
  }

  std::optional<PaneSelection> const no_selection;
  std::optional<PaneMoveSession> const no_move;
  std::optional<std::string> pane_view_tray_key;
  if (displayed_tray_id != trays.active_id()) {
    pane_view_tray_key = displayed_tray_id.key();
  }
  ParentPaneView const pane_view{
      .layout = *displayed_layout,
      .focused_pane = displayed_focused_pane,
      .maximized = displayed_maximized,
      .selection = using_active_tray_decorations ? trays.active_pane_selection() : no_selection,
      .move = using_active_tray_decorations ? trays.active_pane_move_session() : no_move,
      .tray_key = std::move(pane_view_tray_key),
  };
  std::string message = serialize_parent_status(status, pane_view);
  message.push_back('\n');
  write_all(*status_descriptor, message);
}

void write_active_surface_input(TrayManager& trays, AgentContext& agent,
                                WorkspaceServices& services, std::string_view const bytes) {
  if (services.search_editor_overlay != nullptr) {
    services.search_editor_overlay->write_input(bytes);
    return;
  }
  if (services.search_history_overlay != nullptr) {
    services.search_history_overlay->write_input(bytes);
    return;
  }
  if (services.clipboard.overlay != nullptr) {
    services.clipboard.overlay->write_input(bytes);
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
         session->state != AgentSessionState::CLOSED && session->location.tray_key == tray_key &&
         session->location.pane_id == pane_id;
}

std::string render_agent_picker_preview(TrayManager const& trays, AgentContext const& agent) {
  if (agent.overlay == nullptr) {
    return {};
  }
  base::TerminalSize const region = agent.overlay->available_region_above();
  if (region.rows <= 0 || region.cols <= 0) {
    return {};
  }

  std::optional<AgentSessionId> const highlighted = agent.overlay->highlighted_session_id();
  AgentSession const* const session =
      highlighted.has_value() ? agent.runtime.find(*highlighted) : nullptr;
  std::optional<std::string> pane_preview;
  if (session != nullptr && session->state != AgentSessionState::ARCHIVED &&
      session->state != AgentSessionState::CLOSED) {
    base::TerminalSize const content_size{
        .rows = std::max(0, region.rows - 1),
        .cols = region.cols,
    };
    pane_preview = trays.pane_preview_output(session->location.tray_key, session->location.pane_id,
                                             TerminalPosition{.row = 1, .column = 0}, content_size);
  }
  return render_agent_picker_preview_surface(AgentPickerPreviewInput{
      .region = region,
      .session = session,
      .pane_preview = std::move(pane_preview),
  });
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
                           WorkspaceServices const& services, bool const browser_pane_view) {
  if (services.search_editor_overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    write_all(PARENT_OUTPUT_DESCRIPTOR, services.search_editor_overlay->redraw_output());
    return;
  }
  if (services.search_history_overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    write_all(PARENT_OUTPUT_DESCRIPTOR, services.search_history_overlay->redraw_output());
    return;
  }
  if (services.clipboard.overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    write_all(PARENT_OUTPUT_DESCRIPTOR, services.clipboard.overlay->redraw_output());
    return;
  }
  if (agent.overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    if (!browser_pane_view) {
      write_all(PARENT_OUTPUT_DESCRIPTOR, render_agent_picker_preview(trays, agent));
    }
    write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
    return;
  }
  WorktreeManagementOverlay const* const overlay = trays.active_worktree_management_overlay();
  if (browser_pane_view) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    if (overlay != nullptr) {
      write_all(PARENT_OUTPUT_DESCRIPTOR, overlay->redraw_output());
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

bool is_interrupted_session(AgentSession const& session) {
  return session.state == AgentSessionState::NEEDS_ACTION &&
         session.needs_action_reason == AgentNeedsActionReason::INTERRUPTED;
}

FocusOrResumeResult focus_or_resume_session(
    AgentSessionId const& session_id, TrayManager& trays, AgentContext& agent,
    std::optional<base::FileDescriptor> const view_descriptor) {
  AgentSession const* existing = agent.runtime.find(session_id);
  if (existing == nullptr) {
    return {};
  }
  bool const pane_present = trays.has_pane(existing->location.tray_key, existing->location.pane_id);
  bool const pane_back_at_shell_prompt =
      pane_present &&
      trays.pane_is_prompt_ready(existing->location.tray_key, existing->location.pane_id) &&
      !trays.pane_has_foreground_process(existing->location.tray_key, existing->location.pane_id);
  if (pane_back_at_shell_prompt && existing->state != AgentSessionState::ARCHIVED &&
      existing->state != AgentSessionState::CLOSED && !is_interrupted_session(*existing)) {
    static_cast<void>(agent.runtime.reconcile_pane_returned_to_prompt(
        existing->location.tray_key, existing->location.pane_id, current_agent_timestamp()));
    existing = agent.runtime.find(session_id);
    if (existing == nullptr) {
      return {.changed = true, .sources_invalidated = false};
    }
  }
  AgentSession const session = *existing;
  bool const needs_resume = session.state == AgentSessionState::ARCHIVED ||
                            session.state == AgentSessionState::CLOSED ||
                            is_interrupted_session(session) || !pane_present;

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
                              AgentContext const& agent, WorkspaceServices const& services,
                              std::optional<base::FileDescriptor> const status_descriptor,
                              bool const browser_pane_view, bool const status_published) {
  if (services.search_editor_overlay != nullptr) {
    return;
  }
  if (services.search_history_overlay != nullptr) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    }
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return;
  }
  if (services.clipboard.overlay != nullptr) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    }
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return;
  }
  if (agent.overlay != nullptr) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    }
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return;
  }
  WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
  if (overlay == nullptr) {
    return;
  }
  if (overlay->take_full_redraw_request()) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    }
    redraw_active_surface(trays, agent, services, browser_pane_view);
  } else {
    write_all(PARENT_OUTPUT_DESCRIPTOR,
              browser_pane_view ? overlay->redraw_output()
                                : trays.active_worktree_management_overlay_redraw_output(true));
  }
}

bool dispatch_parent_command(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                             AgentContext& agent, WorkspaceServices& services,
                             ParentInputCommand const& command, TerminalSize const size,
                             std::optional<base::FileDescriptor> const status_descriptor,
                             bool const browser_pane_view, bool& status_published) {
  if (services.search_editor_overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      services.search_editor_overlay->write_input("\x1b");
    }
    return false;
  }
  if (services.search_history_overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      services.search_history_overlay.reset();
      services.search_history_overlay_queries.clear();
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
      return true;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          services.search_history_overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          services.search_history_overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          services.search_history_overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          services.search_history_overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          services.search_history_overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    return false;
  }
  ClipboardContext& clipboard = services.clipboard;
  if (clipboard.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      clipboard.overlay.reset();
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
      return true;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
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
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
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
        publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
        status_published = true;
        redraw_active_surface(trays, agent, services, browser_pane_view);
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
    publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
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
    publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    status_published = true;
  }
  if (effects.redraw) {
    redraw_active_surface(trays, agent, services, browser_pane_view);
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

bool process_pending_pane_pastes(TrayManager& trays, AgentContext& agent,
                                 ClipboardContext& clipboard) {
  if (agent.pending_pane_pastes.empty()) {
    return false;
  }
  auto const now = std::chrono::steady_clock::now();
  bool any_stalled = false;
  std::vector<PendingPanePaste> remaining;
  remaining.reserve(agent.pending_pane_pastes.size());
  std::vector<std::pair<std::string, PaneId>> busy_panes;
  for (PendingPanePaste& paste : agent.pending_pane_pastes) {
    std::pair<std::string, PaneId> const key{paste.tray_key, paste.pane_id};
    if (std::ranges::find(busy_panes, key) != busy_panes.end()) {
      paste.last_progress_at = now;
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
      if (*written > 0U) {
        paste.offset += *written;
        paste.last_progress_at = now;
      } else if ((now - paste.last_progress_at) >= PASTE_STALL_TIMEOUT) {
        any_stalled = true;
        clipboard.manager.set_notice("Paste timed out: pane stopped reading input");
        continue;
      }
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
          .send_at = now + std::chrono::milliseconds(60),
      });
    }
  }
  agent.pending_pane_pastes = std::move(remaining);
  return any_stalled;
}

struct PanePasteRequest {
  std::string_view tray_key;
  PaneId pane_id;
  std::string_view text;
  bool submit_enter_after = false;
};

bool enqueue_pane_paste(TrayManager& trays, AgentContext& agent, ClipboardContext& clipboard,
                        PanePasteRequest const request) {
  std::optional<std::string> payload =
      trays.build_pane_paste_payload(request.tray_key, request.pane_id, request.text);
  if (!payload.has_value()) {
    return false;
  }
  std::size_t queued_bytes = 0U;
  for (PendingPanePaste const& pending : agent.pending_pane_pastes) {
    if (pending.tray_key == request.tray_key && pending.pane_id == request.pane_id &&
        pending.offset < pending.payload.size()) {
      queued_bytes += pending.payload.size() - pending.offset;
    }
  }
  if (payload->size() > MAX_QUEUED_PASTE_BYTES_PER_PANE ||
      queued_bytes > MAX_QUEUED_PASTE_BYTES_PER_PANE - payload->size()) {
    clipboard.manager.set_notice("Paste queue full for target pane");
    return false;
  }
  agent.pending_pane_pastes.push_back(PendingPanePaste{
      .tray_key = std::string(request.tray_key),
      .pane_id = request.pane_id,
      .payload = std::move(*payload),
      .offset = 0U,
      .submit_enter_after = request.submit_enter_after,
      .last_progress_at = std::chrono::steady_clock::now(),
  });
  static_cast<void>(process_pending_pane_pastes(trays, agent, clipboard));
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
    WorkspaceServices const& services, AgentProvider const provider,
    std::optional<std::string> initial_prompt, ParentChannels const channels) {
  AgentLaunchResult result;
  AgentSessionTimestamp const now = current_agent_timestamp();
  std::string const active_tray_key = trays.active_id().key();
  PaneId target_pane = trays.active_focused_pane_id();
  bool const stopping_archived_foreground =
      std::ranges::any_of(agent.pending_kills, [&](PendingProcessKill const& pending) {
        return pending.tray_key == active_tray_key && pending.pane_id == target_pane;
      });
  if (!stopping_archived_foreground &&
      trays.pane_prompt_generation(active_tray_key, target_pane) > 0U &&
      trays.pane_has_foreground_process(active_tray_key, target_pane)) {
    PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, target_pane);
    target_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
    result.sources_invalidated = true;
    result.redraw = true;
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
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
      cleanup_prompt_file_from_command(plan.command);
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
                                     AgentContext& agent, WorkspaceServices& services,
                                     std::string_view const payload, TerminalSize const size,
                                     ParentChannels const channels) {
  clipboard_wire::BrowserClipboardAction action;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &action, options).ok()) {
    return false;
  }

  ClipboardContext& clipboard = services.clipboard;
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
    if (kind == "copy" && copy_text.empty() && services.ipc != nullptr) {
      if (std::optional<EditorVisualSelection> const sel = services.ipc->request_visual_selection(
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
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
                                   {.source_label = "editor", .sync_browser = true});
      } else {
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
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
      if (services.search_editor_overlay != nullptr) {
        write_bracketed_paste_to_overlay(*services.search_editor_overlay, top->text);
        clipboard.manager.clear_notice();
      } else {
        std::string const tray_key = trays.active_id().key();
        PaneId const pane_id = trays.active_focused_pane_id();
        if (enqueue_pane_paste(
                trays, agent, clipboard,
                PanePasteRequest{.tray_key = tray_key, .pane_id = pane_id, .text = top->text})) {
          clipboard.manager.clear_notice();
          if (trays.pane_has_foreground_process(tray_key, pane_id)) {
            agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
          }
        } else {
          publish = true;
        }
      }
    } else {
      clipboard.manager.set_notice("Clipboard is empty");
      publish = true;
    }
  } else if (kind == "pasteToSelectionSearch") {
    clipboard.manager.reload_if_changed();
    std::optional<ClipboardEntry> const top = clipboard.manager.latest();
    if (top.has_value()) {
      send_selection_search_paste_event(channels.view, top->text);
    } else {
      clipboard.manager.set_notice("Clipboard is empty");
      publish = true;
    }
  } else if (kind == "editSelectionSearch") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    clipboard.overlay.reset();
    agent.overlay.reset();
    trays.clear_active_worktree_management_overlay();
    services.search_history_overlay.reset();
    services.search_history_overlay_queries.clear();
    services.search_editor_overlay.reset();
    try {
      services.search_editor_overlay =
          TextEditorOverlay::start(configured_editor_executable(), action.text(),
                                   trays.active_snapshot().working_directory, size);
      write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
      publish = true;
      sources_invalidated = true;
    } catch (std::exception const& error) {
      clipboard.manager.set_notice(std::string("Unable to open search editor: ") + error.what());
      publish = true;
    }
  } else if (kind == "recordSelectionSearch") {
    if (services.search_history.record(action.text())) {
      send_selection_search_history_event(channels.view, services.search_history.entries());
    }
  } else if (kind == "requestSelectionSearchHistory") {
    static_cast<void>(services.search_history.reload_if_changed());
    send_selection_search_history_event(channels.view, services.search_history.entries());
  } else if (kind == "openSelectionSearchHistory") {
    static_cast<void>(services.search_history.reload_if_changed());
    if (services.search_history.entries().empty()) {
      clipboard.manager.set_notice("Search history is empty");
      publish = true;
    } else {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
      clipboard.overlay.reset();
      agent.overlay.reset();
      trays.clear_active_worktree_management_overlay();
      services.search_editor_overlay.reset();
      services.search_history_overlay_queries = services.search_history.entries();
      services.search_history_overlay = PathPickerOverlay::start(
          clipboard.fzf_executable,
          build_selection_search_history_rows(services.search_history_overlay_queries),
          "Search History> ", size, 0U, selection_search_preview_command(services),
          /*tab_delimited_id_column=*/true);
      publish = true;
      redraw = true;
      sources_invalidated = true;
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
        broadcast_clipboard_change(services, channels.view, *promoted,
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
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

bool handle_file_search_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                       AgentContext& agent, WorkspaceServices& services,
                                       std::string_view const payload,
                                       ParentChannels const channels) {
  search_wire::BrowserFileSearchAction action;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &action, options).ok()) {
    return false;
  }

  ClipboardContext& clipboard = services.clipboard;
  FileSearchContext& fs = services.file_search;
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
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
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
      std::size_t const total_paths = fs.last_response->all_matched_paths.size();
      std::size_t const count = std::min(total_paths, MAX_COPY_ALL_FILE_PATHS);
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
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
                                   {.source_label = "fileSearch", .sync_browser = true});
        if (total_paths > MAX_COPY_ALL_FILE_PATHS) {
          fs.notice = "Copied first " + std::to_string(MAX_COPY_ALL_FILE_PATHS) + " of " +
                      std::to_string(total_paths) + " matching paths (capped)";
        } else {
          fs.notice = "Copied " + std::to_string(count) + " file path" + (count == 1U ? "" : "s");
        }
      }
      publish = true;
    }
  } else if (kind == "previewFile") {
    if (!action.path().empty()) {
      std::filesystem::path target_path(action.path());
      if (target_path.is_relative()) {
        target_path = (effective_file_search_root(trays, fs) / target_path).lexically_normal();
      }
      FilePreviewResponse const preview = read_file_preview(FilePreviewRequest{
          .file_path = target_path,
          .target_line = action.line(),
          .context_lines = 40,
      });
      send_file_search_preview_event(channels.view, action.search_id(), preview);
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
      bool editor_timed_out = false;
      std::optional<std::string> editor_error;
      if (!action.force_new_pane() && services.ipc != nullptr) {
        std::vector<PaneId> candidate_panes;
        if (services.ipc->has_editor_in_pane(active_tray_key, focused_pane)) {
          candidate_panes.push_back(focused_pane);
        }
        for (PaneId const candidate : services.ipc->editor_panes_in_tray(active_tray_key)) {
          if (candidate != focused_pane && trays.has_pane(active_tray_key, candidate)) {
            candidate_panes.push_back(candidate);
          }
        }
        for (PaneId const editor_pane : candidate_panes) {
          EditorOpenTabResult const tab_result = services.ipc->request_open_tab(
              active_tray_key, editor_pane, target_path.string(), line);
          if (tab_result.ok) {
            if (editor_pane != focused_pane) {
              static_cast<void>(trays.focus_active_pane(editor_pane));
              redraw = true;
            }
            opened_in_tab = true;
            publish = true;
            break;
          }
          if (tab_result.timed_out) {
            editor_timed_out = true;
          } else if (!editor_error.has_value()) {
            editor_error = tab_result.error;
          }
        }
        if (!opened_in_tab && editor_error.has_value()) {
          fs.notice = "Editor tab failed: " + *editor_error;
          publish = true;
          opened_in_tab = true;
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
          publish_parent_status(trays, dispatcher, agent, services, channels.status);
          static_cast<void>(
              wait_for_pane_prompt_ready(trays, trays.active_id(), target_pane, channels.view));
        }
        std::vector<std::string> const cmd = editor_open_file_command(
            configured_editor_executable(), target_path, line, services.editor_scripts);
        if (!trays.launch_command_in_pane(active_tray_key, target_pane, cmd)) {
          fs.notice = "Pane is busy or shell prompt is not ready";
        } else if (editor_timed_out) {
          fs.notice = "Existing editor unresponsive; opened in new pane";
        }
        publish = true;
      }
    }
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

std::optional<QuotedPromptContext> resolve_editor_quoted_context(
    TrayManager const& trays, WorkspaceIpcChannel* const ipc,
    agent_wire::BrowserAgentAction const& action, bool const allow_editor_fallback) {
  if (!action.quoted_text().empty()) {
    return QuotedPromptContext{
        .text = action.quoted_text(),
        .source_label = action.quoted_source().empty() ? "Selection" : action.quoted_source(),
        .language = action.quoted_language(),
    };
  }
  if (!allow_editor_fallback || ipc == nullptr) {
    return std::nullopt;
  }
  std::optional<EditorVisualSelection> const sel =
      ipc->request_visual_selection(trays.active_id().key(), trays.active_focused_pane_id());
  if (!sel.has_value() || sel->text.empty()) {
    return std::nullopt;
  }
  std::string label = sel->file;
  if (!label.empty() && sel->start_line > 0) {
    label += ":" + std::to_string(sel->start_line);
    if (sel->end_line > sel->start_line) {
      label += "-" + std::to_string(sel->end_line);
    }
  }
  return QuotedPromptContext{
      .text = sel->text,
      .source_label = label.empty() ? "Editor selection" : std::move(label),
      .language = sel->filetype,
  };
}

bool handle_agent_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, WorkspaceServices& services,
                                 std::string_view const payload, TerminalSize const size,
                                 ParentChannels const channels) {
  agent_wire::BrowserAgentAction action;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(payload, &action, options).ok()) {
    return false;
  }

  ClipboardContext& clipboard = services.clipboard;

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
    std::optional<QuotedPromptContext> resolved_quoted =
        resolve_editor_quoted_context(trays, services.ipc.get(), action, true);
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
          if (enqueue_pane_paste(trays, agent, clipboard,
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
      std::optional<QuotedPromptContext> resolved_quoted = resolve_editor_quoted_context(
          trays, services.ipc.get(), action, action.initial_prompt().empty());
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
              trays, dispatcher, agent, services, *provider, std::move(prompt), channels);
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
      if (AgentSession const* const existing = agent.runtime.find(*id);
          existing != nullptr && existing->state != AgentSessionState::CLOSED &&
          !is_interrupted_session(*existing)) {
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
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

bool route_parent_input_to_active_tray(TrayManager& trays, std::string_view const bytes,
                                       ParentInputDecoder& input_decoder,
                                       ParentCommandDispatcher& command_dispatcher,
                                       AgentContext& agent, WorkspaceServices& services,
                                       TerminalSize const size,
                                       std::optional<base::FileDescriptor> const status_descriptor,
                                       bool const browser_pane_view) {
  bool sources_invalidated = false;
  bool status_published = false;
  if (browser_pane_view) {
    if (!command_dispatcher.command_mode()) {
      write_active_surface_input(trays, agent, services, bytes);
    }
  } else {
    for (ParentInputEvent const& event : input_decoder.consume(bytes)) {
      if (LiteralInputEvent const* const literal = std::get_if<LiteralInputEvent>(&event);
          literal != nullptr) {
        if (!command_dispatcher.command_mode()) {
          write_active_surface_input(trays, agent, services, literal->bytes);
        }
        continue;
      }

      ParentInputCommand const& command = std::get<CommandInputEvent>(event).command;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, services, command, size,
                                  status_descriptor, browser_pane_view, status_published) ||
          sources_invalidated;
    }
  }

  redraw_overlay_if_active(trays, command_dispatcher, agent, services, status_descriptor,
                           browser_pane_view, status_published);
  return sources_invalidated;
}

bool forward_parent_input_to_active_tray(
    TrayManager& trays, ParentInputDecoder& input_decoder,
    ParentCommandDispatcher& command_dispatcher, AgentContext& agent, WorkspaceServices& services,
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
      command_dispatcher, agent, services, size, status_descriptor, browser_pane_view);
}

struct TrayOutputDrawResult {
  bool returned_to_prompt = false;
  bool agent_state_changed = false;
};

TrayOutputDrawResult draw_tray_output(TrayManager& trays, AgentContext& agent,
                                      WorkspaceServices const& services,
                                      TrayPaneOutputSource const& source,
                                      std::optional<base::FileDescriptor> const view_descriptor) {
  ClipboardContext const& clipboard = services.clipboard;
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
    return draw_result;
  }
  if (services.search_editor_overlay != nullptr || services.search_history_overlay != nullptr ||
      clipboard.overlay != nullptr) {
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
                          AgentContext& agent, WorkspaceServices& services,
                          base::FileDescriptor const view_descriptor, std::string& view_buffer,
                          TerminalSize const size,
                          std::optional<base::FileDescriptor> const status_descriptor) {
  ClipboardContext& clipboard = services.clipboard;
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
        if (services.search_editor_overlay != nullptr ||
            services.search_history_overlay != nullptr || agent.overlay != nullptr ||
            clipboard.overlay != nullptr || trays.active_worktree_management_overlay() != nullptr) {
          redraw_active_surface(trays, agent, services, true);
        }
      }
    } else if (auto const* const command = std::get_if<PaneViewCommand>(&*message);
               command != nullptr) {
      bool status_published = false;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, services, command->command,
                                  size, status_descriptor, true, status_published) ||
          sources_invalidated;
      redraw_overlay_if_active(trays, command_dispatcher, agent, services, status_descriptor, true,
                               status_published);
    } else if (auto const* const agent_action = std::get_if<PaneViewAgentAction>(&*message);
               agent_action != nullptr) {
      sources_invalidated =
          handle_agent_browser_action(
              trays, command_dispatcher, agent, services, agent_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const clip_action = std::get_if<PaneViewClipboardAction>(&*message);
               clip_action != nullptr) {
      sources_invalidated =
          handle_clipboard_browser_action(
              trays, command_dispatcher, agent, services, clip_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const search_action = std::get_if<PaneViewFileSearchAction>(&*message);
               search_action != nullptr) {
      sources_invalidated =
          handle_file_search_browser_action(
              trays, command_dispatcher, agent, services, search_action->payload,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const focus = std::get_if<PaneViewFocus>(&*message); focus != nullptr) {
      if (services.search_editor_overlay == nullptr && services.search_history_overlay == nullptr &&
          agent.overlay == nullptr && clipboard.overlay == nullptr &&
          trays.active_worktree_management_overlay() == nullptr &&
          !command_dispatcher.pane_close_pending() && !trays.active_pane_selection().has_value() &&
          !trays.active_pane_move_session().has_value() &&
          !agent.runtime.pending_archive_confirmation().has_value() &&
          focus->tray_key == trays.active_id().key() &&
          focus->pane_id != trays.active_focused_pane_id() &&
          trays.focus_active_pane(focus->pane_id)) {
        static_cast<void>(agent.runtime.acknowledge_focused_pane(focus->tray_key, focus->pane_id,
                                                                 current_agent_timestamp()));
        publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      }
    }
  }
}

void synchronize_active_tray_size_if_changed(
    TrayManager& trays, ParentCommandDispatcher const& command_dispatcher, AgentContext& agent,
    WorkspaceServices& services, TerminalSize& last_size,
    std::optional<base::FileDescriptor> const status_descriptor, bool const browser_pane_view) {
  TerminalSize const current_size = terminal_size_from(PARENT_OUTPUT_DESCRIPTOR);
  if (same_size(current_size, last_size)) {
    return;
  }
  trays.resize_active(current_size);
  if (agent.overlay != nullptr) {
    agent.overlay->resize(current_size);
  }
  if (services.clipboard.overlay != nullptr) {
    services.clipboard.overlay->resize(current_size);
  }
  if (services.search_editor_overlay != nullptr) {
    services.search_editor_overlay->resize(current_size);
  }
  if (services.search_history_overlay != nullptr) {
    services.search_history_overlay->resize(current_size);
  }
  publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
  redraw_active_surface(trays, agent, services, browser_pane_view);
  last_size = current_size;
}

int run_exec_agent_command(std::span<char*> const arguments) {
  if (arguments.size() < 3U) {
    std::cerr << "usage: workspace_parent --exec-agent <claude|codex|antigravity> [-- args...]\n";
    return 2;
  }
  std::string_view const raw_provider(arguments[2]);
  std::optional<AgentProvider> provider = parse_agent_provider_wire_name(raw_provider);
  if (!provider.has_value() && raw_provider == "agy") {
    provider = AgentProvider::ANTIGRAVITY;
  }
  if (!provider.has_value()) {
    std::cerr << "workspace_parent: unknown agent provider: " << raw_provider << '\n';
    return 2;
  }

  std::size_t arg_index = 3U;
  if (arg_index < arguments.size() && std::string_view(arguments[arg_index]) == "--") {
    ++arg_index;
  }
  std::vector<std::string> user_args;
  user_args.reserve(arguments.size() - arg_index);
  for (; arg_index < arguments.size(); ++arg_index) {
    user_args.emplace_back(arguments[arg_index]);
  }

  std::string const provider_name(agent_provider_wire_name(*provider));
  if (setenv("MOE_AGENT_PROVIDER", provider_name.c_str(), 1) != 0) {
    std::cerr << "workspace_parent: failed to set MOE_AGENT_PROVIDER: " << std::strerror(errno)
              << '\n';
    return 126;
  }
  if (*provider == AgentProvider::ANTIGRAVITY) {
    static_cast<void>(setenv("AGY_CLI_OSC7501", "on", 1));
  }

  std::filesystem::path forwarder;
  if (has_value(std::getenv("MOE_AGENT_EVENT_SOCKET"))) {
    if (char const* const env_forwarder = std::getenv("MOE_AGENT_HOOK_FORWARDER");
        has_value(env_forwarder)) {
      forwarder = env_forwarder;
    } else {
      forwarder = current_parent_executable();
    }
  }

  if (should_register_cli_agent_launch(*provider, user_args) &&
      !has_value(std::getenv("MOE_AGENT_LAUNCH_ID"))) {
    if (std::optional<std::string> const launch_id = register_cli_agent_launch(provider_name);
        launch_id.has_value()) {
      static_cast<void>(setenv("MOE_AGENT_LAUNCH_ID", launch_id->c_str(), 1));
    }
  }

  AgentProviderCommands const commands = configured_agent_provider_commands();
  std::vector<std::string> const exec_command =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = *provider,
          .configured_command = agent_launch_command(*provider, commands),
          .user_args = std::move(user_args),
          .event_forwarder_executable = std::move(forwarder),
          .codex_hook_mode = configured_codex_hook_injection_mode(),
      });

  std::vector<char*> argv;
  argv.reserve(exec_command.size() + 1U);
  for (std::string const& part : exec_command) {
    argv.push_back(const_cast<char*>(part.c_str()));
  }
  argv.push_back(nullptr);

  ::execvp(argv[0], argv.data());
  std::cerr << "workspace_parent: failed to exec " << exec_command.front() << ": "
            << std::strerror(errno) << '\n';
  return 127;
}

}  // namespace

int run_workspace_parent() {
  stop_requested = 0;
  std::signal(SIGTERM, handle_stop_signal);
  std::signal(SIGINT, handle_stop_signal);

  // Clear per-pane / per-agent env vars inherited when launching moe from inside another moe
  // instance or agent shell so panes in this instance always wire cleanly to this server.
  static_cast<void>(::unsetenv("MOE_AGENT_LAUNCH_ID"));
  static_cast<void>(::unsetenv("MOE_AGENT_PROVIDER"));
  static_cast<void>(::unsetenv("MOE_TRAY_KEY"));
  static_cast<void>(::unsetenv("MOE_PANE_ID"));
  static_cast<void>(::unsetenv("MOE_ORIG_ZDOTDIR"));

  struct ShellIntegrationCleanupGuard {
    ~ShellIntegrationCleanupGuard() { cleanup_shell_integration_dir(); }
  };
  ShellIntegrationCleanupGuard const shell_integration_cleanup;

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
  static_cast<void>(cleanup_stale_prompt_files());
  std::unique_ptr<WorkspaceIpcChannel> ipc_channel = WorkspaceIpcChannel::start();
  std::optional<EditorIntegrationPaths> const editor_scripts = ensure_editor_integration_scripts();
  std::optional<PaneInitScriptPaths> const pane_init_scripts = ensure_pane_init_scripts();
  std::filesystem::path const login_shell = configured_login_shell();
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
  if (pane_init_scripts.has_value()) {
    std::filesystem::path const& init_script = login_shell.filename() == "fish"
                                                   ? pane_init_scripts->fish_script
                                                   : pane_init_scripts->posix_script;
    shell_env.push_back("MOE_PANE_INIT_SCRIPT=" + init_script.string());
  }
  WorkspaceServices services{
      .clipboard =
          ClipboardContext{
              .manager = ClipboardManager::load_or_recover(ClipboardStore::default_directory()),
              .overlay = nullptr,
              .parent_executable = parent_executable,
              .fzf_executable = fzf_executable,
          },
      .file_search = {},
      .ipc = std::move(ipc_channel),
      .editor_scripts = editor_scripts,
      .search_editor_overlay = nullptr,
      .search_history =
          SelectionSearchHistory::load_or_recover(SelectionSearchHistory::default_store_path()),
      .search_history_overlay = nullptr,
      .search_history_overlay_queries = {},
  };
  ClipboardContext& clipboard = services.clipboard;
  auto last_clipboard_poll_at = std::chrono::steady_clock::now();
  auto last_agent_process_poll_at = last_clipboard_poll_at;

  std::unique_ptr<TrayManager> trays = TrayManager::start(TrayConfig{
      .command = interactive_shell_command(login_shell),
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
  publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);

  while (stop_requested == 0) {
    process_pending_kills(*trays, agent);
    if (process_pending_pane_pastes(*trays, agent, clipboard)) {
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
    }
    process_pending_delayed_writes(*trays, agent);
    if (!browser_pane_view && agent.preview_redraw_dirty && clipboard.overlay == nullptr &&
        services.search_editor_overlay == nullptr && services.search_history_overlay == nullptr) {
      maybe_redraw_agent_picker_preview(*trays, agent, /*force=*/false);
    }

    if (trays->destroy_exited_trays()) {
      static_cast<void>(reconcile_closed_or_missing_panes(*trays, agent));
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
      redraw_active_surface(*trays, agent, services, browser_pane_view);
    }

    auto const steady_now = std::chrono::steady_clock::now();
    if ((steady_now - last_agent_process_poll_at) >= AGENT_PROCESS_POLL_INTERVAL) {
      last_agent_process_poll_at = steady_now;
      bool any_process_changed = drain_agent_provider_events(*trays, agent);
      std::size_t const exited = agent.runtime.reconcile_exited_pane_processes(
          [&trays](std::string_view const tray_key, PaneId const pane_id) {
            return trays->pane_has_foreground_process(tray_key, pane_id);
          },
          current_agent_timestamp());
      if (any_process_changed || exited > 0U) {
        reload_agent_overlay_if_open(agent);
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
      }
    }

    if ((steady_now - last_clipboard_poll_at) >= CLIPBOARD_SYNC_POLL_INTERVAL) {
      last_clipboard_poll_at = steady_now;
      if (clipboard.manager.reload_if_changed()) {
        if (std::optional<ClipboardEntry> const top = clipboard.manager.latest(); top.has_value()) {
          broadcast_clipboard_change(services, parent_view_descriptor, *top,
                                     {.source_label = "external", .sync_browser = true});
        }
        if (clipboard.overlay != nullptr) {
          ClipboardView const view = clipboard.overlay->view();
          clipboard.overlay->reload(view,
                                    build_clipboard_picker_rows(clipboard.manager, view,
                                                                current_clipboard_timestamp_ms()),
                                    std::nullopt, clipboard_preview_command(clipboard));
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      }
    }

    AgentSessionTimestamp const loop_now = current_agent_timestamp();
    if (loop_now.milliseconds_since_epoch() -
            agent.last_maintenance_at.milliseconds_since_epoch() >=
        MAINTENANCE_INTERVAL_MS) {
      agent.last_maintenance_at = loop_now;
      static_cast<void>(cleanup_stale_prompt_files());
      std::size_t const maintained = agent.runtime.run_periodic_maintenance(loop_now);
      if (maintained > 0U) {
        reload_agent_overlay_if_open(agent);
      }
      if (maintained > 0U || !agent.runtime.ordered_active_sessions().empty()) {
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      }
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, services, last_size,
                                            parent_status_descriptor, browser_pane_view);

    if (services.file_search.open && !services.file_search.folder_override.has_value() &&
        services.file_search.last_tray_key != trays->active_id().key()) {
      trigger_file_search(*trays, services.file_search);
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
    }

    std::vector<base::FileDescriptor> const agent_event_descriptors =
        agent.event_channel->poll_descriptors();
    std::vector<WorkspaceIpcPollEntry> const ipc_entries =
        services.ipc != nullptr ? services.ipc->poll_entries()
                                : std::vector<WorkspaceIpcPollEntry>{};
    base::FileDescriptor const file_search_notify_fd =
        services.file_search.runner.notification_descriptor();
    std::optional<base::FileDescriptor> const agent_overlay_fd =
        agent.overlay != nullptr ? agent.overlay->process_file_descriptor() : std::nullopt;
    std::optional<base::FileDescriptor> const clipboard_overlay_fd =
        clipboard.overlay != nullptr ? clipboard.overlay->process_file_descriptor() : std::nullopt;
    std::optional<base::FileDescriptor> const search_editor_overlay_fd =
        services.search_editor_overlay != nullptr
            ? services.search_editor_overlay->process_file_descriptor()
            : std::nullopt;
    std::optional<base::FileDescriptor> const search_history_overlay_fd =
        services.search_history_overlay != nullptr
            ? services.search_history_overlay->process_file_descriptor()
            : std::nullopt;
    std::vector<TrayOutputSource> overlay_sources =
        trays->worktree_management_overlay_output_sources();
    std::vector<TrayPaneOutputSource> output_sources = trays->output_sources();
    std::vector<pollfd> descriptors;
    descriptors.reserve(agent_event_descriptors.size() + ipc_entries.size() +
                        overlay_sources.size() + output_sources.size() + 7U);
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
    for (WorkspaceIpcPollEntry const& entry : ipc_entries) {
      short const events = entry.want_write ? static_cast<short>(POLLIN | POLLOUT) : POLLIN;
      descriptors.push_back(pollfd{.fd = entry.descriptor.value(), .events = events, .revents = 0});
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
    std::optional<std::size_t> search_editor_overlay_index;
    if (search_editor_overlay_fd.has_value()) {
      search_editor_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*search_editor_overlay_fd));
    }
    std::optional<std::size_t> search_history_overlay_index;
    if (search_history_overlay_fd.has_value()) {
      search_history_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*search_history_overlay_fd));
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
      if (services.search_editor_overlay != nullptr &&
          services.search_editor_overlay->refresh_process_state() &&
          services.search_editor_overlay->finished()) {
        std::optional<std::string> const edited = services.search_editor_overlay->edited_text();
        std::optional<int> const exit_code = services.search_editor_overlay->exit_code();
        std::string const editor_exe = services.search_editor_overlay->executable();
        services.search_editor_overlay.reset();
        if (!edited.has_value() && exit_code.has_value() &&
            (*exit_code == 126 || *exit_code == 127)) {
          clipboard.manager.set_notice("Search editor failed to start (exit " +
                                       std::to_string(*exit_code) + "): " + editor_exe);
        }
        write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
        send_selection_search_edit_result_event(parent_view_descriptor, edited);
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        redraw_active_surface(*trays, agent, services, browser_pane_view);
      }
      continue;
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, services, last_size,
                                            parent_status_descriptor, browser_pane_view);

    if ((descriptors[file_search_notify_index].revents & POLLIN) != 0) {
      if (std::optional<FileSearchResponse> resp =
              services.file_search.runner.take_completed_response();
          resp.has_value() && resp->search_id == services.file_search.latest_search_id) {
        services.file_search.searching = false;
        services.file_search.error = resp->error;
        send_file_search_results_event(parent_view_descriptor, *resp);
        services.file_search.last_response = std::move(*resp);
        publish_parent_status(*trays, command_dispatcher, agent, services,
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
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
      }
    }

    bool ipc_ready = false;
    bool ipc_writable = false;
    for (std::size_t index = 0U; index < ipc_entries.size(); ++index) {
      short const revents = descriptors[ipc_event_start + index].revents;
      if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        ipc_ready = true;
      }
      if ((revents & POLLOUT) != 0) {
        ipc_writable = true;
      }
    }
    if (ipc_writable && !ipc_ready && services.ipc != nullptr) {
      services.ipc->flush_writable();
    }
    if (ipc_ready && services.ipc != nullptr) {
      bool clipboard_updated = false;
      bool agent_registered = false;
      services.ipc->process_readable(WorkspaceIpcCallbacks{
          .on_clipboard_copy =
              [&](std::string_view const text, std::string_view const source_str,
                  std::optional<EditorPaneIdentity> const& sender) {
                ClipboardPushResult const pushed = clipboard.manager.push(
                    text, parse_clipboard_source(source_str), current_clipboard_timestamp_ms());
                if (pushed.accepted && pushed.entry.has_value()) {
                  clipboard.manager.set_notice(
                      "Copied " + format_clipboard_byte_size(pushed.entry->metadata.byte_size));
                  broadcast_clipboard_change(
                      services, parent_view_descriptor, *pushed.entry,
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
                  services.ipc->send_clipboard_update(editor, top->text);
                }
              },
          .on_register_cli_agent =
              [&](CliAgentRegistrationRequest const& request) -> std::optional<std::string> {
            std::optional<AgentProvider> const provider =
                parse_agent_provider_wire_name(request.provider);
            if (!provider.has_value()) {
              return std::nullopt;
            }
            std::optional<AgentSessionLocation> const location =
                resolve_pane_location(*trays, request.tray_key, request.pane_id);
            if (!location.has_value()) {
              return std::nullopt;
            }
            AgentSessionId const session_id =
                agent.runtime.register_cli_launch(*provider, *location, current_agent_timestamp());
            agent_registered = true;
            return session_id.value();
          },
      });
      if (agent_registered) {
        reload_agent_overlay_if_open(agent);
      }
      if (clipboard_updated || agent_registered) {
        if (clipboard_updated && clipboard.overlay != nullptr) {
          ClipboardView const view = clipboard.overlay->view();
          clipboard.overlay->reload(view,
                                    build_clipboard_picker_rows(clipboard.manager, view,
                                                                current_clipboard_timestamp_ms()),
                                    std::nullopt, clipboard_preview_command(clipboard));
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        } else if (agent_registered && agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      }
    }

    if (view_descriptor_index.has_value() &&
        (descriptors[*view_descriptor_index].revents & POLLIN) != 0) {
      if (!parent_view_descriptor.has_value()) {
        throw std::logic_error("pane view poll index has no descriptor");
      }
      if (read_pane_view_input(*trays, command_dispatcher, agent, services,
                               parent_view_descriptor.value(), parent_view_buffer, last_size,
                               parent_status_descriptor)) {
        continue;
      }
    }

    if ((descriptors[0].revents & POLLIN) != 0) {
      if (forward_parent_input_to_active_tray(*trays, input_decoder, command_dispatcher, agent,
                                              services, last_size, parent_status_descriptor,
                                              browser_pane_view)) {
        continue;
      }
    }

    if (services.search_editor_overlay != nullptr && search_editor_overlay_index.has_value() &&
        search_editor_overlay_fd.has_value()) {
      std::optional<base::FileDescriptor> const current_overlay_fd =
          services.search_editor_overlay->process_file_descriptor();
      if (current_overlay_fd.has_value() &&
          current_overlay_fd->value() == search_editor_overlay_fd->value()) {
        pollfd const& descriptor = descriptors[*search_editor_overlay_index];
        if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          static_cast<void>(services.search_editor_overlay->read_process_output());
          if (std::optional<std::string> const output =
                  services.search_editor_overlay->take_pending_output();
              output.has_value()) {
            write_all(PARENT_OUTPUT_DESCRIPTOR, *output);
          }
        }
        static_cast<void>(services.search_editor_overlay->refresh_process_state());
        if (services.search_editor_overlay->finished()) {
          std::optional<std::string> const edited = services.search_editor_overlay->edited_text();
          std::optional<int> const exit_code = services.search_editor_overlay->exit_code();
          std::string const editor_exe = services.search_editor_overlay->executable();
          services.search_editor_overlay.reset();
          if (!edited.has_value() && exit_code.has_value() &&
              (*exit_code == 126 || *exit_code == 127)) {
            clipboard.manager.set_notice("Search editor failed to start (exit " +
                                         std::to_string(*exit_code) + "): " + editor_exe);
          }
          write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
          send_selection_search_edit_result_event(parent_view_descriptor, edited);
          publish_parent_status(*trays, command_dispatcher, agent, services,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, services, browser_pane_view);
          continue;
        }
      }
    }

    if (services.search_history_overlay != nullptr && search_history_overlay_index.has_value() &&
        search_history_overlay_fd.has_value()) {
      std::optional<base::FileDescriptor> const current_overlay_fd =
          services.search_history_overlay->process_file_descriptor();
      if (current_overlay_fd.has_value() &&
          current_overlay_fd->value() == search_history_overlay_fd->value()) {
        pollfd const& descriptor = descriptors[*search_history_overlay_index];
        bool changed = false;
        if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          changed = services.search_history_overlay->read_process_output();
        }
        changed = services.search_history_overlay->refresh_process_state() || changed;
        if (services.search_history_overlay->finished()) {
          std::optional<std::size_t> const selected =
              services.search_history_overlay->selected_index();
          std::optional<std::string> picked;
          if (selected.has_value() && *selected < services.search_history_overlay_queries.size()) {
            picked = services.search_history_overlay_queries[*selected];
          }
          services.search_history_overlay.reset();
          services.search_history_overlay_queries.clear();
          if (picked.has_value()) {
            if (services.search_history.record(*picked)) {
              send_selection_search_history_event(parent_view_descriptor,
                                                  services.search_history.entries());
            }
            send_selection_search_history_picked_event(parent_view_descriptor, *picked);
          }
          publish_parent_status(*trays, command_dispatcher, agent, services,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, services, browser_pane_view);
          continue;
        }
        if (changed) {
          write_all(PARENT_OUTPUT_DESCRIPTOR, services.search_history_overlay->redraw_output());
        }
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
              broadcast_clipboard_change(services, parent_view_descriptor, *promoted,
                                         {.source_label = "promote", .sync_browser = true});
              std::string const tray_key = trays->active_id().key();
              PaneId const pane_id = trays->active_focused_pane_id();
              static_cast<void>(enqueue_pane_paste(
                  *trays, agent, clipboard,
                  PanePasteRequest{
                      .tray_key = tray_key, .pane_id = pane_id, .text = promoted->text}));
              if (trays->pane_has_foreground_process(tray_key, pane_id)) {
                agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
              }
            }
          }
          publish_parent_status(*trays, command_dispatcher, agent, services,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, services, browser_pane_view);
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
                 before->state == AgentSessionState::CLOSED ||
                 (before->state == AgentSessionState::NEEDS_ACTION &&
                  before->needs_action_reason == AgentNeedsActionReason::INTERRUPTED) ||
                 !trays->has_pane(before->location.tray_key, before->location.pane_id) ||
                 (trays->pane_is_prompt_ready(before->location.tray_key,
                                              before->location.pane_id) &&
                  !trays->pane_has_foreground_process(before->location.tray_key,
                                                      before->location.pane_id)));
            static_cast<void>(
                focus_or_resume_session(*selected, *trays, agent, parent_view_descriptor));
            if (pending_quote.has_value()) {
              if (AgentSession const* const target = agent.runtime.find(*selected);
                  target != nullptr && target->state != AgentSessionState::ARCHIVED &&
                  target->state != AgentSessionState::CLOSED &&
                  trays->has_pane(target->location.tray_key, target->location.pane_id)) {
                send_open_existing_session_composer_event(parent_view_descriptor, *target,
                                                          *pending_quote, will_resume);
              }
            }
          }
          publish_parent_status(*trays, command_dispatcher, agent, services,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, services, browser_pane_view);
          continue;
        }
        if (changed) {
          if (agent.overlay->highlighted_session_id() != previous_highlighted) {
            if (browser_pane_view) {
              publish_parent_status(*trays, command_dispatcher, agent, services,
                                    parent_status_descriptor);
              write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
            } else {
              maybe_redraw_agent_picker_preview(*trays, agent, /*force=*/true);
            }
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
                  *trays, command_dispatcher, agent, services, pending.provider, std::nullopt,
                  ParentChannels{.status = parent_status_descriptor,
                                 .view = parent_view_descriptor}));
            }
          }
          publish_parent_status(*trays, command_dispatcher, agent, services,
                                parent_status_descriptor);
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        } catch (std::exception const& error) {
          write_all(PARENT_OUTPUT_DESCRIPTOR,
                    "\r\nWorktree switch failed: " + std::string(error.what()) + "\r\n");
        }
        continue;
      }
      if (changed && overlay_sources[index].tray_id == trays->active_id()) {
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (overlay->take_full_redraw_request()) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        } else if (services.search_editor_overlay == nullptr &&
                   services.search_history_overlay == nullptr && agent.overlay == nullptr &&
                   clipboard.overlay == nullptr) {
          write_all(PARENT_OUTPUT_DESCRIPTOR,
                    browser_pane_view
                        ? overlay->redraw_output()
                        : trays->active_worktree_management_overlay_redraw_output(true));
        }
      }
    }

    std::vector<std::pair<std::string, PaneId>> panes_returned_to_prompt;
    bool any_pane_agent_state_changed = false;
    for (std::size_t index = 0; index < output_sources.size(); ++index) {
      pollfd const& descriptor = descriptors[tray_descriptor_start + index];
      if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        TrayOutputDrawResult const draw_result = draw_tray_output(
            *trays, agent, services, output_sources[index], parent_view_descriptor);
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
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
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
  if (arguments.size() == 4 && std::string_view(arguments[1]) == "--selection-search-preview") {
    std::string_view const index_arg(arguments[3]);
    std::size_t index = 0U;
    std::from_chars_result const parsed =
        std::from_chars(index_arg.data(), index_arg.data() + index_arg.size(), index);
    if (parsed.ec != std::errc{} || parsed.ptr != index_arg.data() + index_arg.size()) {
      return 0;
    }
    SelectionSearchHistory const history =
        SelectionSearchHistory::load_or_recover(std::filesystem::path(arguments[2]));
    if (std::optional<std::string> const entry = history.entry_at(index); entry.has_value()) {
      std::cout << *entry << '\n';
    }
    return 0;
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
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--exec-agent") {
    return run_exec_agent_command(arguments);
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
