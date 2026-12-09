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
#include "src/parent/input/command/parent_input_command.h"
#include "src/parent/input/event/parent_input_event.h"
#include "src/parent/input/parent_input_decoder.h"
#include "src/parent/overlay/path_picker_overlay.h"
#include "src/parent/pane/pane_geometry.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/runtime/parent_command_dispatcher_config.h"
#include "src/parent/runtime/raw_terminal_mode_guard.h"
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
  AgentSessionTimestamp last_maintenance_at;
};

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

ParentOverlayKind active_overlay_kind(TrayManager const& trays, AgentContext const& agent) {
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

void publish_parent_status(TrayManager const& trays, ParentCommandDispatcher const& dispatcher,
                           AgentContext const& agent,
                           std::optional<base::FileDescriptor> const status_descriptor) {
  if (!status_descriptor.has_value()) {
    return;
  }

  WorktreeManagementOverlay const* const worktree_overlay =
      agent.overlay == nullptr ? trays.active_worktree_management_overlay() : nullptr;
  ParentStatus const status{
      .command_mode = dispatcher.command_mode(),
      .active_tray = trays.active_id(),
      .overlay = active_overlay_kind(trays, agent),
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
                                std::string_view const bytes) {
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

void redraw_active_surface(TrayManager const& trays, AgentContext const& agent,
                           bool const browser_pane_view) {
  if (agent.overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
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
                              AgentContext const& agent,
                              std::optional<base::FileDescriptor> const status_descriptor,
                              bool const browser_pane_view, bool const status_published) {
  if (agent.overlay != nullptr) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
    }
    redraw_active_surface(trays, agent, browser_pane_view);
    return;
  }
  WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
  if (overlay == nullptr) {
    return;
  }
  if (overlay->take_full_redraw_request()) {
    if (!status_published) {
      publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
    }
    redraw_active_surface(trays, agent, browser_pane_view);
  } else {
    write_all(PARENT_OUTPUT_DESCRIPTOR,
              trays.active_worktree_management_overlay_redraw_output(true));
  }
}

bool dispatch_parent_command(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                             AgentContext& agent, ParentInputCommand const& command,
                             TerminalSize const size,
                             std::optional<base::FileDescriptor> const status_descriptor,
                             bool const browser_pane_view, bool& status_published) {
  if (agent.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      bool closed_overlay = false;
      if (agent.runtime.pending_archive_confirmation().has_value()) {
        agent.runtime.cancel_archive_confirmation();
      } else {
        agent.overlay.reset();
        closed_overlay = true;
      }
      publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, browser_pane_view);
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
        publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
        status_published = true;
        redraw_active_surface(trays, agent, browser_pane_view);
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
    publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
    status_published = true;
    return false;
  }

  if (std::holds_alternative<SwitchAnonymousTrayCommand>(command) ||
      std::holds_alternative<SwitchPreviousTrayCommand>(command) ||
      std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
    agent.runtime.cancel_archive_confirmation();
  }

  std::string const before_tray_key = trays.active_id().key();
  PaneId const before_focused_pane = trays.active_focused_pane_id();
  ParentCommandDispatchEffects const effects = command_dispatcher.dispatch(command, size);
  bool const reconciled = reconcile_closed_or_missing_panes(trays, agent);
  std::string const after_tray_key = trays.active_id().key();
  PaneId const after_focused_pane = trays.active_focused_pane_id();
  bool const focused_onto_pane =
      (after_tray_key != before_tray_key || after_focused_pane != before_focused_pane) &&
      agent.overlay == nullptr && trays.active_worktree_management_overlay() == nullptr;
  bool const acknowledged =
      focused_onto_pane && agent.runtime.acknowledge_focused_pane(
                               after_tray_key, after_focused_pane, current_agent_timestamp());
  if (effects.publish_status || reconciled || acknowledged) {
    publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
    status_published = true;
  }
  if (effects.redraw) {
    redraw_active_surface(trays, agent, browser_pane_view);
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

struct ParentChannels {
  std::optional<base::FileDescriptor> status;
  std::optional<base::FileDescriptor> view;
};

bool handle_agent_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, std::string_view const payload,
                                 TerminalSize const size, ParentChannels const channels) {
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
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
    } else {
      trays.clear_active_worktree_management_overlay();
      agent.overlay = AgentSessionOverlay::start(
          agent.fzf_executable, AgentPickerView::RECENT,
          build_agent_picker_rows(agent.runtime, AgentPickerView::RECENT, now), size);
    }
    publish = true;
    redraw = true;
    sources_invalidated = true;
  } else if (kind == "quickJump") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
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
      if (agent.overlay != nullptr) {
        agent.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      std::string const active_tray_key = trays.active_id().key();
      PaneId target_pane = trays.active_focused_pane_id();
      if (trays.pane_prompt_generation(active_tray_key, target_pane) > 0U &&
          trays.pane_has_foreground_process(active_tray_key, target_pane)) {
        PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, target_pane);
        target_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
        sources_invalidated = true;
        redraw = true;
        publish_parent_status(trays, dispatcher, agent, channels.status);
        static_cast<void>(
            wait_for_pane_prompt_ready(trays, trays.active_id(), target_pane, channels.view));
      }
      std::optional<AgentSessionLocation> const loc =
          resolve_pane_location(trays, active_tray_key, target_pane);
      if (loc.has_value()) {
        AgentLaunchPlan const plan = agent.runtime.prepare_launch(
            *provider, *loc, trays.pane_is_prompt_ready(active_tray_key, target_pane),
            *agent.event_channel, now);
        if (plan.session_id.has_value()) {
          if (!trays.launch_command_in_pane(loc->tray_key, loc->pane_id, plan.command)) {
            agent.runtime.rollback_launch(*plan.session_id);
            agent.runtime.set_status_notice("Pane is busy or shell prompt is not ready");
          }
        }
        publish = true;
      }
    }
  } else if (kind == "focus") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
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
    publish_parent_status(trays, dispatcher, agent, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, true);
  }
  return sources_invalidated;
}

bool route_parent_input_to_active_tray(TrayManager& trays, std::string_view const bytes,
                                       ParentInputDecoder& input_decoder,
                                       ParentCommandDispatcher& command_dispatcher,
                                       AgentContext& agent, TerminalSize const size,
                                       std::optional<base::FileDescriptor> const status_descriptor,
                                       bool const browser_pane_view) {
  bool sources_invalidated = false;
  bool status_published = false;
  if (browser_pane_view) {
    if (!command_dispatcher.command_mode()) {
      write_active_surface_input(trays, agent, bytes);
    }
  } else {
    for (ParentInputEvent const& event : input_decoder.consume(bytes)) {
      if (LiteralInputEvent const* const literal = std::get_if<LiteralInputEvent>(&event);
          literal != nullptr) {
        if (!command_dispatcher.command_mode()) {
          write_active_surface_input(trays, agent, literal->bytes);
        }
        continue;
      }

      ParentInputCommand const& command = std::get<CommandInputEvent>(event).command;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, command, size,
                                  status_descriptor, browser_pane_view, status_published) ||
          sources_invalidated;
    }
  }

  redraw_overlay_if_active(trays, command_dispatcher, agent, status_descriptor, browser_pane_view,
                           status_published);
  return sources_invalidated;
}

bool forward_parent_input_to_active_tray(
    TrayManager& trays, ParentInputDecoder& input_decoder,
    ParentCommandDispatcher& command_dispatcher, AgentContext& agent, TerminalSize const size,
    std::optional<base::FileDescriptor> const status_descriptor, bool const browser_pane_view) {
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
      command_dispatcher, agent, size, status_descriptor, browser_pane_view);
}

struct TrayOutputDrawResult {
  bool returned_to_prompt = false;
  bool agent_state_changed = false;
};

TrayOutputDrawResult draw_tray_output(TrayManager& trays, AgentContext& agent,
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
    if (agent.overlay == nullptr &&
        trays.active_worktree_management_overlay_previews(source.tray_id)) {
      write_all(PARENT_OUTPUT_DESCRIPTOR,
                trays.active_worktree_management_overlay_redraw_output(true));
    }
    return draw_result;
  }
  if (agent.overlay != nullptr) {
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
                          AgentContext& agent, base::FileDescriptor const view_descriptor,
                          std::string& view_buffer, TerminalSize const size,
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
        if (agent.overlay != nullptr || trays.active_worktree_management_overlay() != nullptr) {
          redraw_active_surface(trays, agent, true);
        }
      }
    } else if (auto const* const command = std::get_if<PaneViewCommand>(&*message);
               command != nullptr) {
      bool status_published = false;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, command->command, size,
                                  status_descriptor, true, status_published) ||
          sources_invalidated;
      redraw_overlay_if_active(trays, command_dispatcher, agent, status_descriptor, true,
                               status_published);
    } else if (auto const* const agent_action = std::get_if<PaneViewAgentAction>(&*message);
               agent_action != nullptr) {
      sources_invalidated =
          handle_agent_browser_action(
              trays, command_dispatcher, agent, agent_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const focus = std::get_if<PaneViewFocus>(&*message); focus != nullptr) {
      if (agent.overlay == nullptr && trays.active_worktree_management_overlay() == nullptr &&
          !command_dispatcher.pane_close_pending() && !trays.active_pane_selection().has_value() &&
          !trays.active_pane_move_session().has_value() &&
          !agent.runtime.pending_archive_confirmation().has_value() &&
          focus->tray_key == trays.active_id().key() &&
          focus->pane_id != trays.active_focused_pane_id() &&
          trays.focus_active_pane(focus->pane_id)) {
        static_cast<void>(agent.runtime.acknowledge_focused_pane(focus->tray_key, focus->pane_id,
                                                                 current_agent_timestamp()));
        publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
      }
    }
  }
}

void synchronize_active_tray_size_if_changed(
    TrayManager& trays, ParentCommandDispatcher const& command_dispatcher, AgentContext& agent,
    TerminalSize& last_size, std::optional<base::FileDescriptor> const status_descriptor,
    bool const browser_pane_view) {
  TerminalSize const current_size = terminal_size_from(PARENT_OUTPUT_DESCRIPTOR);
  if (same_size(current_size, last_size)) {
    return;
  }
  trays.resize_active(current_size);
  if (agent.overlay != nullptr) {
    agent.overlay->resize(current_size);
  }
  publish_parent_status(trays, command_dispatcher, agent, status_descriptor);
  redraw_active_surface(trays, agent, browser_pane_view);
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
      .last_maintenance_at = start_now,
  };

  std::unique_ptr<TrayManager> trays = TrayManager::start(TrayConfig{
      .command = interactive_shell_command(configured_login_shell()),
      .working_directory = configured_home_directory(),
      .initial_size = last_size,
      .estimate_layout_sizes = !parent_view_descriptor.has_value(),
      .shell_environment =
          std::vector<std::string>{
              "MOE_AGENT_EVENT_SOCKET=" + agent.event_channel->socket_path().string(),
              "MOE_AGENT_HOOK_FORWARDER=" + parent_executable.string(),
              "AGY_CLI_OSC7501=on",
          },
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
  publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);

  while (stop_requested == 0) {
    process_pending_kills(*trays, agent);

    if (trays->destroy_exited_trays()) {
      static_cast<void>(reconcile_closed_or_missing_panes(*trays, agent));
      publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
      redraw_active_surface(*trays, agent, browser_pane_view);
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
      if (maintained > 0U || !agent.runtime.ordered_active_sessions().empty()) {
        publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
      }
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, last_size,
                                            parent_status_descriptor, browser_pane_view);

    std::vector<base::FileDescriptor> const agent_event_descriptors =
        agent.event_channel->poll_descriptors();
    std::optional<base::FileDescriptor> const agent_overlay_fd =
        agent.overlay != nullptr ? agent.overlay->process_file_descriptor() : std::nullopt;
    std::vector<TrayOutputSource> overlay_sources =
        trays->worktree_management_overlay_output_sources();
    std::vector<TrayPaneOutputSource> output_sources = trays->output_sources();
    std::vector<pollfd> descriptors;
    descriptors.reserve(agent_event_descriptors.size() + overlay_sources.size() +
                        output_sources.size() + 3U);
    descriptors.push_back(readable_descriptor(PARENT_INPUT_DESCRIPTOR));
    std::optional<std::size_t> view_descriptor_index;
    if (parent_view_descriptor.has_value()) {
      view_descriptor_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*parent_view_descriptor));
    }
    std::size_t const agent_event_start = descriptors.size();
    for (base::FileDescriptor const fd : agent_event_descriptors) {
      descriptors.push_back(readable_descriptor(fd));
    }
    std::optional<std::size_t> agent_overlay_index;
    if (agent_overlay_fd.has_value()) {
      agent_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*agent_overlay_fd));
    }
    std::size_t const overlay_descriptor_start = descriptors.size();
    for (TrayOutputSource const& source : overlay_sources) {
      descriptors.push_back(readable_descriptor(source.file_descriptor));
    }
    std::size_t const tray_descriptor_start = descriptors.size();
    for (TrayPaneOutputSource const& source : output_sources) {
      descriptors.push_back(readable_descriptor(source.file_descriptor));
    }

    int const result = poll(descriptors.data(), static_cast<nfds_t>(descriptors.size()),
                            POLL_TIMEOUT_MILLISECONDS);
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

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, last_size,
                                            parent_status_descriptor, browser_pane_view);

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
        publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, browser_pane_view);
        }
      }
    }

    if (view_descriptor_index.has_value() &&
        (descriptors[*view_descriptor_index].revents & POLLIN) != 0) {
      if (!parent_view_descriptor.has_value()) {
        throw std::logic_error("pane view poll index has no descriptor");
      }
      if (read_pane_view_input(*trays, command_dispatcher, agent, parent_view_descriptor.value(),
                               parent_view_buffer, last_size, parent_status_descriptor)) {
        continue;
      }
    }

    if ((descriptors[0].revents & POLLIN) != 0) {
      if (forward_parent_input_to_active_tray(*trays, input_decoder, command_dispatcher, agent,
                                              last_size, parent_status_descriptor,
                                              browser_pane_view)) {
        continue;
      }
    }

    if (agent.overlay != nullptr && agent_overlay_index.has_value() &&
        agent_overlay_fd.has_value()) {
      std::optional<base::FileDescriptor> const current_overlay_fd =
          agent.overlay->process_file_descriptor();
      if (current_overlay_fd.has_value() &&
          current_overlay_fd->value() == agent_overlay_fd->value()) {
        pollfd const& descriptor = descriptors[*agent_overlay_index];
        bool changed = false;
        if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
          changed = agent.overlay->read_process_output();
        }
        changed = agent.overlay->refresh_process_state() || changed;
        if (agent.overlay->finished()) {
          std::optional<AgentSessionId> const selected = agent.overlay->selected_session_id();
          agent.overlay.reset();
          if (selected.has_value()) {
            static_cast<void>(
                focus_or_resume_session(*selected, *trays, agent, parent_view_descriptor));
          }
          publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
          redraw_active_surface(*trays, agent, browser_pane_view);
          continue;
        }
        if (changed) {
          write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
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
          publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
          redraw_active_surface(*trays, agent, browser_pane_view);
        } catch (std::exception const& error) {
          write_all(PARENT_OUTPUT_DESCRIPTOR,
                    "\r\nWorktree switch failed: " + std::string(error.what()) + "\r\n");
        }
        continue;
      }
      if (changed && overlay_sources[index].tray_id == trays->active_id()) {
        publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
        if (overlay->take_full_redraw_request()) {
          redraw_active_surface(*trays, agent, browser_pane_view);
        } else if (agent.overlay == nullptr) {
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
        TrayOutputDrawResult const draw_result =
            draw_tray_output(*trays, agent, output_sources[index], parent_view_descriptor);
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
        publish_parent_status(*trays, command_dispatcher, agent, parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, browser_pane_view);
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
