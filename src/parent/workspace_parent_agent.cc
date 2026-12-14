#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/base/file_descriptor.h"
#include "src/base/private_temp_file.h"
#include "src/base/process_id.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_provider_event_channel.h"
#include "src/parent/agent/agent_provider_event_router.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_overlay.h"
#include "src/parent/agent/agent_session_picker_model.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/pane/pane_geometry.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/workspace_parent_wire.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/overlay/worktree_overlay_process.h"
#include "src/parent/worktree/provision/worktree_provisioner.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/parent/worktree/removal/worktree_removal_request.h"
#include "src/parent/worktree/removal/worktree_remover.h"

namespace moe::parent {

using base::TerminalSize;

namespace {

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

bool is_interrupted_session(AgentSession const& session) {
  return session.state == AgentSessionState::NEEDS_ACTION &&
         session.needs_action_reason == AgentNeedsActionReason::INTERRUPTED;
}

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
      try {
        static_cast<void>(trays.switch_to_worktree(root));
        return true;
      } catch (std::exception const&) {
        return false;
      }
    }
  }
  return false;
}

std::optional<TrayId> parse_tray_id_from_key(TrayManager const& trays,
                                             std::string_view const tray_key) {
  if (tray_key.empty()) {
    return std::nullopt;
  }
  if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(tray_key); snap.has_value()) {
    return snap->id;
  }
  if (std::optional<TrayNumber> const number = parse_anonymous_tray_number(tray_key);
      number.has_value()) {
    return TrayId::anonymous(*number);
  }
  constexpr std::string_view WORKTREE_PREFIX = "worktree:";
  if (tray_key.starts_with(WORKTREE_PREFIX)) {
    std::filesystem::path const raw_path(tray_key.substr(WORKTREE_PREFIX.size()));
    if (raw_path.empty() || !raw_path.is_absolute()) {
      return std::nullopt;
    }
    std::error_code error;
    std::filesystem::path const normalized = std::filesystem::weakly_canonical(raw_path, error);
    return TrayId::worktree(error == std::error_code{} ? normalized : raw_path);
  }
  return std::nullopt;
}

std::optional<std::string> last_non_empty_transcript_line(WorktreeOverlayProcess const& process) {
  std::string current = base::trim_ascii_whitespace(process.transcript_line());
  if (!current.empty()) {
    return current;
  }
  std::vector<std::string> const& lines = process.transcript_lines();
  for (std::string const& line : std::ranges::reverse_view(lines)) {
    std::string trimmed = base::trim_ascii_whitespace(line);
    if (!trimmed.empty()) {
      return trimmed;
    }
  }
  return std::nullopt;
}

std::optional<QuotedPromptContext> resolve_editor_quoted_context(
    TrayManager const& trays, WorkspaceIpcChannel* const ipc,
    BrowserAgentActionPayload const& action, bool const allow_editor_fallback) {
  if (!action.quoted_text.empty()) {
    return QuotedPromptContext{
        .text = action.quoted_text,
        .source_label = action.quoted_source.empty() ? "Selection" : action.quoted_source,
        .language = action.quoted_language,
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

bool is_mobile_pane_visible(AgentContext const& agent, std::string_view const tray_key,
                            PaneId const pane_id) {
  return agent.mobile_document_visible && agent.mobile_visible_pane.has_value() &&
         std::chrono::steady_clock::now() <= agent.mobile_visibility_expires_at &&
         agent.mobile_visible_tray_key == tray_key && *agent.mobile_visible_pane == pane_id;
}

bool has_pty_control_chars(std::string_view const value) noexcept {
  return std::ranges::any_of(value, [](char const c) noexcept {
    auto const byte = static_cast<unsigned char>(c);
    return byte < 0x20U || byte == 0x7FU;
  });
}

struct VerifiedLaunchPaths {
  std::filesystem::path ticket_file;
  std::filesystem::path claimed_file;
  std::filesystem::path status_file;
  std::filesystem::path directory;
};

std::vector<std::string> wrap_command_verified_launch(std::filesystem::path const& parent_exe,
                                                      VerifiedLaunchPaths const& paths,
                                                      std::vector<std::string> command) {
  std::vector<std::string> wrapped;
  wrapped.reserve(command.size() + 7U);
  wrapped.push_back(parent_exe.string());
  wrapped.emplace_back("--verified-launch");
  wrapped.push_back(paths.ticket_file.string());
  wrapped.push_back(paths.claimed_file.string());
  wrapped.push_back(paths.status_file.string());
  wrapped.push_back(paths.directory.string());
  wrapped.emplace_back("--");
  wrapped.insert(wrapped.end(), std::make_move_iterator(command.begin()),
                 std::make_move_iterator(command.end()));
  return wrapped;
}

std::string wait_for_launch_status_file(
    TrayManager& trays, TrayId const& tray_id, PaneId const pane_id,
    std::filesystem::path const& status_file,
    std::optional<base::FileDescriptor> const view_descriptor,
    std::chrono::milliseconds const timeout = std::chrono::milliseconds(1500)) {
  auto const deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (is_parent_shutdown_requested()) {
      return "shutdown";
    }
    {
      std::ifstream input(status_file, std::ios::binary);
      std::string content;
      if (input.is_open() && std::getline(input, content) && !content.empty()) {
        return base::trim_ascii_whitespace(std::move(content));
      }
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
      break;
    }
    pollfd pfd{.fd = pane_fd->value(), .events = POLLIN, .revents = 0};
    int const ready = ::poll(&pfd, 1, 15);
    if (ready < 0 && errno == EINTR) {
      if (is_parent_shutdown_requested()) {
        return "shutdown";
      }
      continue;
    }
    if (ready > 0 && (pfd.revents & POLLIN) != 0) {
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
  std::ifstream input(status_file, std::ios::binary);
  std::string content;
  if (input.is_open() && std::getline(input, content)) {
    return base::trim_ascii_whitespace(std::move(content));
  }
  return {};
}

std::vector<std::string> wrap_command_in_directory_if_needed(TrayManager const& trays,
                                                             AgentSessionLocation const& loc,
                                                             std::vector<std::string> command) {
  if (loc.workspace_path.empty()) {
    return command;
  }
  std::optional<std::filesystem::path> const live_cwd =
      trays.pane_working_directory(loc.tray_key, loc.pane_id);
  if (live_cwd.has_value() && *live_cwd == loc.workspace_path) {
    return command;
  }
  std::vector<std::string> wrapped;
  wrapped.reserve(command.size() + 5U);
  wrapped.emplace_back("/bin/sh");
  wrapped.emplace_back("-c");
  wrapped.emplace_back(R"(cd -- "$1" && shift && exec "$@")");
  wrapped.emplace_back("moe-cd");
  wrapped.push_back(loc.workspace_path.string());
  wrapped.insert(wrapped.end(), std::make_move_iterator(command.begin()),
                 std::make_move_iterator(command.end()));
  return wrapped;
}

}  // namespace

bool reconcile_closed_or_missing_panes(
    TrayManager& trays, AgentContext& agent, WorkspaceServices& services,
    std::optional<std::string_view> const extra_removed_tray_key) {
  AgentSessionTimestamp const now = current_agent_timestamp();
  DiscussionTimestamp const disc_now(now.milliseconds_since_epoch());
  bool changed = false;
  std::vector<std::string> const destroyed = trays.take_destroyed_tray_keys();
  for (std::string const& tray_key : destroyed) {
    changed = agent.runtime.archive_tray(tray_key, now) > 0U || changed;
    changed = services.discussion.manager.archive_tray(tray_key, disc_now) > 0U || changed;
  }
  if (extra_removed_tray_key.has_value() && !extra_removed_tray_key->empty()) {
    changed = agent.runtime.archive_tray(*extra_removed_tray_key, now) > 0U || changed;
    changed =
        services.discussion.manager.archive_tray(*extra_removed_tray_key, disc_now) > 0U || changed;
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
  bool const any_changed = changed || reconciled_missing > 0U;
  if (any_changed) {
    services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
  }
  return any_changed;
}

std::optional<AgentSessionLocation> resolve_pane_location(TrayManager const& trays,
                                                          WorkspaceServices const& services,
                                                          std::string_view const tray_key,
                                                          PaneId const pane_id) {
  if (!trays.has_pane(tray_key, pane_id)) {
    return std::nullopt;
  }
  std::optional<TraySnapshot> const snapshot = trays.tray_snapshot(tray_key);
  if (!snapshot.has_value()) {
    return std::nullopt;
  }
  std::optional<std::filesystem::path> const live_cwd =
      trays.pane_working_directory(tray_key, pane_id);
  return AgentSessionLocation{
      .tray_key = snapshot->id.key(),
      .tray_label = format_tray_display_name(snapshot->id, services),
      .workspace_path =
          (live_cwd.has_value() && !live_cwd->empty()) ? *live_cwd : snapshot->working_directory,
      .pane_id = pane_id,
  };
}

void reload_agent_overlay_if_open(AgentContext& agent, WorkspaceServices const& services,
                                  std::optional<AgentSessionId> const& keep_id,
                                  std::optional<std::string> const& keep_discussion_id) {
  if (agent.overlay == nullptr) {
    return;
  }
  AgentPickerView const view = agent.overlay->view();
  std::vector<AgentSessionPickerRow> rows =
      agent.pending_existing_session_quote.has_value()
          ? build_agent_picker_rows(agent.runtime, view, current_agent_timestamp())
          : services.discussion.queue.build_unified_picker_rows(
                agent.runtime, services.discussion.manager, view,
                current_agent_timestamp().milliseconds_since_epoch());
  agent.overlay->reload(view, std::move(rows), keep_id, keep_discussion_id);
}

bool wait_for_pane_prompt_ready(TrayManager& trays, TrayId const& tray_id, PaneId const pane_id,
                                std::optional<base::FileDescriptor> const view_descriptor) {
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
  while (std::chrono::steady_clock::now() < deadline) {
    if (is_parent_shutdown_requested()) {
      return false;
    }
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
    int const ready = ::poll(&pfd, 1, 25);
    if (ready < 0 && errno == EINTR) {
      if (is_parent_shutdown_requested()) {
        return false;
      }
      continue;
    }
    if (ready > 0 && (pfd.revents & POLLIN) != 0) {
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

bool drain_agent_provider_events(TrayManager const& trays, AgentContext& agent,
                                 WorkspaceServices const& services) {
  bool any_state_changed = false;
  AgentSessionTimestamp const event_now = current_agent_timestamp();
  for (std::string const& message : agent.event_channel->read_messages()) {
    AgentProviderEventRouteResult const routed = agent.runtime.handle_provider_event(
        message,
        AgentProviderEventRouteContext{
            .received_at = event_now,
            // Completions enter Unread on desktop until acknowledged, but clear
            // immediately if the mobile app is actively focused on that pane.
            .is_pane_visible =
                [&agent](std::string_view const tray_key, PaneId const pane_id) {
                  return is_mobile_pane_visible(agent, tray_key, pane_id);
                },
            .resolve_pane_location =
                [&trays, &services](std::string_view const tray_key, PaneId const pane_id) {
                  return resolve_pane_location(trays, services, tray_key, pane_id);
                },
            .allocate_session_id = {},
        });
    any_state_changed = routed.state_changed || any_state_changed;
  }
  return any_state_changed;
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
    WorkspaceServices const& services, std::optional<base::FileDescriptor> const view_descriptor,
    bool const force_acknowledge_if_focused) {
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
        (!was_already_focused || force_acknowledge_if_focused) && now_focused &&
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
    if (!std::filesystem::is_directory(session.location.workspace_path, error) || error) {
      agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::WORKSPACE_UNAVAILABLE,
                                        "Resume unavailable: workspace directory no longer exists");
      return {.changed = true, .sources_invalidated = false};
    }
    if (has_pty_control_chars(session.location.workspace_path.string())) {
      agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::WORKSPACE_UNAVAILABLE,
                                        "Resume unavailable: workspace path contains control "
                                        "characters");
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
    target =
        resolve_pane_location(trays, services, session.location.tray_key, session.location.pane_id);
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

    if (!trays.pane_is_prompt_ready(trays.active_id().key(), trays.active_focused_pane_id()) &&
        trays.pane_prompt_generation(trays.active_id().key(), trays.active_focused_pane_id()) ==
            0U) {
      static_cast<void>(wait_for_pane_prompt_ready(
          trays, trays.active_id(), trays.active_focused_pane_id(), view_descriptor));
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
    target = resolve_pane_location(trays, services, trays.active_id().key(),
                                   trays.active_focused_pane_id());
  }

  if (!target.has_value()) {
    agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                      "Resume failed: unable to locate destination pane");
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  if (!session.location.workspace_path.empty()) {
    target->workspace_path = session.location.workspace_path;
  }

  AgentResumePlan const plan =
      agent.runtime.prepare_resume(session_id, *target, *agent.event_channel);
  if (plan.error.has_value()) {
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  std::vector<std::string> const exec_command =
      wrap_command_in_directory_if_needed(trays, *target, plan.command);
  if (!trays.launch_command_in_pane(target->tray_key, target->pane_id, exec_command)) {
    agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                      "Resume failed: destination pane is busy");
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  static_cast<void>(agent.runtime.commit_resume(session_id, *target, now));
  return {.changed = true, .sources_invalidated = sources_invalidated};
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
                                 AgentContext& agent, WorkspaceServices& services,
                                 QuotedPromptContext quoted, TerminalSize const size) {
  agent.runtime.cancel_archive_confirmation();
  dispatcher.cancel_pending_pane_close();
  services.clipboard.overlay.reset();
  services.ledger.overlay.reset();
  trays.clear_active_worktree_management_overlay();
  agent.pending_tray_launch.reset();
  agent.pending_existing_session_quote = std::move(quoted);
  agent.overlay = AgentSessionOverlay::start(
      agent.fzf_executable, AgentPickerView::RECENT,
      build_agent_picker_rows(agent.runtime, AgentPickerView::RECENT, current_agent_timestamp()),
      size, std::nullopt, std::string("Send Quote to Agent"));
}

AgentLaunchResult launch_agent_in_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices const& services, std::string_view const target_tray_key,
    AgentProvider const provider, std::optional<std::string> initial_prompt,
    ParentChannels const channels, AgentLaunchProvenance provenance,
    std::optional<std::filesystem::path> working_directory_override) {
  AgentLaunchResult result;
  result.tray_key = std::string(target_tray_key);
  std::optional<TraySnapshot> const tray_snap = trays.tray_snapshot(target_tray_key);
  std::optional<PaneId> maybe_target_pane = trays.tray_focused_pane_id(target_tray_key);
  if (!tray_snap.has_value() || !maybe_target_pane.has_value()) {
    result.error = "Target tray is not open";
    return result;
  }
  if (working_directory_override.has_value() && !working_directory_override->empty()) {
    std::error_code dir_error;
    if (!std::filesystem::is_directory(*working_directory_override, dir_error) || dir_error) {
      result.error = "Workspace directory does not exist: " + working_directory_override->string();
      return result;
    }
    if (::access(working_directory_override->c_str(), R_OK | X_OK) != 0) {
      result.error =
          "Workspace directory is not accessible: " + working_directory_override->string();
      return result;
    }
    if (has_pty_control_chars(working_directory_override->string())) {
      result.error = "Workspace directory path contains unsafe control characters";
      return result;
    }
  }
  AgentSessionTimestamp const now = current_agent_timestamp();
  PaneId target_pane = *maybe_target_pane;
  bool const stopping_archived_foreground =
      std::ranges::any_of(agent.pending_kills, [&](PendingProcessKill const& pending) {
        return pending.tray_key == target_tray_key && pending.pane_id == target_pane;
      });
  if (!stopping_archived_foreground &&
      trays.pane_prompt_generation(target_tray_key, target_pane) > 0U &&
      trays.pane_has_foreground_process(target_tray_key, target_pane)) {
    PaneSplitAxis const axis = auto_split_axis_for_pane(trays, target_tray_key, target_pane);
    std::optional<PaneId> const split_pane =
        trays.split_tray_focused_pane(target_tray_key, axis, PaneInsertion::AFTER);
    if (!split_pane.has_value()) {
      result.error = "Unable to split pane in target tray";
      return result;
    }
    target_pane = *split_pane;
    result.sources_invalidated = true;
    result.redraw = target_tray_key == trays.active_id().key();
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
    static_cast<void>(wait_for_pane_prompt_ready(trays, tray_snap->id, target_pane, channels.view));
  } else if (!trays.pane_is_prompt_ready(target_tray_key, target_pane) &&
             trays.pane_prompt_generation(target_tray_key, target_pane) == 0U) {
    // Freshly opened unused tray whose shell is still starting up: wait for its first prompt.
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
    static_cast<void>(wait_for_pane_prompt_ready(trays, tray_snap->id, target_pane, channels.view));
  }
  std::optional<AgentSessionLocation> loc =
      resolve_pane_location(trays, services, target_tray_key, target_pane);
  if (!loc.has_value()) {
    result.error = "Unable to resolve destination pane";
    return result;
  }
  if (working_directory_override.has_value() && !working_directory_override->empty()) {
    loc->workspace_path = *working_directory_override;
  }
  AgentLaunchPlan const plan = agent.runtime.prepare_launch(
      provider, *loc, trays.pane_is_prompt_ready(target_tray_key, target_pane),
      *agent.event_channel, now, std::move(initial_prompt), std::move(provenance));
  if (plan.session_id.has_value()) {
    bool const verify_launch =
        working_directory_override.has_value() && !working_directory_override->empty();
    std::optional<VerifiedLaunchPaths> verified_paths;
    struct LaunchRollbackGuard {
      AgentContext& agent_ref;
      AgentSessionId session_id;
      std::vector<std::string> const& plan_command;
      std::optional<VerifiedLaunchPaths> const& paths;
      bool committed = false;

      void commit() noexcept { committed = true; }

      ~LaunchRollbackGuard() {
        if (paths.has_value()) {
          std::error_code ignored;
          std::filesystem::remove(paths->ticket_file, ignored);
          std::filesystem::remove(paths->claimed_file, ignored);
          std::filesystem::remove(paths->status_file, ignored);
          std::filesystem::remove(paths->status_file.string() + ".tmp", ignored);
        }
        if (!committed) {
          cleanup_prompt_file_from_command(plan_command);
          try {
            agent_ref.runtime.rollback_launch(session_id);
          } catch (std::exception const& rollback_error) {
            std::cerr << "workspace_parent: rollback launch failed: " << rollback_error.what()
                      << '\n';
          }
        }
      }
    } rollback_guard{
        .agent_ref = agent,
        .session_id = *plan.session_id,
        .plan_command = plan.command,
        .paths = verified_paths,
        .committed = false,
    };

    std::vector<std::string> exec_command = plan.command;
    if (verify_launch) {
      std::filesystem::path const ticket_file = base::create_private_temp_file(
          base::default_user_private_directory("moe-verified-launch"), "ticket", "1");
      verified_paths = VerifiedLaunchPaths{
          .ticket_file = ticket_file,
          .claimed_file = std::filesystem::path(ticket_file.string() + ".claimed"),
          .status_file = std::filesystem::path(ticket_file.string() + ".status"),
          .directory = loc->workspace_path,
      };
      exec_command =
          wrap_command_verified_launch(services.parent_executable, *verified_paths, plan.command);
    }
    if (!trays.launch_command_in_pane(loc->tray_key, loc->pane_id, exec_command)) {
      agent.runtime.set_status_notice("Pane is busy or shell prompt is not ready");
      result.error = "Pane is busy or shell prompt is not ready";
      return result;
    }
    if (verified_paths.has_value()) {
      std::string launch_status = wait_for_launch_status_file(
          trays, tray_snap->id, loc->pane_id, verified_paths->status_file, channels.view);
      if (launch_status.empty() || launch_status == "shutdown") {
        // Atomically revoke the launch ticket before deciding rollback: if unlink succeeds,
        // --verified-launch cannot win rename() and will never execute the provider. If ENOENT,
        // it already claimed the ticket, so wait briefly for its real exec outcome.
        if (::unlink(verified_paths->ticket_file.c_str()) != 0 && errno == ENOENT &&
            launch_status != "shutdown") {
          launch_status = wait_for_launch_status_file(trays, tray_snap->id, loc->pane_id,
                                                      verified_paths->status_file, channels.view,
                                                      std::chrono::milliseconds(500));
        }
      }
      if (launch_status != "ok") {
        std::string err;
        if (launch_status.starts_with("cd_fail:")) {
          err = "Handoff failed: unable to enter workspace directory " +
                loc->workspace_path.string() + " (" + launch_status.substr(8U) + ")";
        } else if (launch_status.starts_with("exec_fail:")) {
          err = "Handoff failed: unable to start implementer (" + launch_status.substr(10U) + ")";
        } else {
          err = "Handoff interrupted before implementer started";
        }
        agent.runtime.set_status_notice(err);
        result.error = err;
        return result;
      }
    }
    rollback_guard.commit();
    result.launched = true;
    result.session_id = *plan.session_id;
    result.pane_id = loc->pane_id;
  } else {
    result.error = plan.error;
  }
  return result;
}

AgentLaunchResult launch_agent_in_active_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices const& services, AgentProvider const provider,
    std::optional<std::string> initial_prompt, ParentChannels const channels,
    AgentLaunchProvenance provenance) {
  return launch_agent_in_tray(trays, dispatcher, agent, services, trays.active_id().key(), provider,
                              std::move(initial_prompt), channels, std::move(provenance));
}

bool open_tray_selector_for_agent(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  AgentProvider const provider,
                                  std::optional<QuotedPromptContext> quoted,
                                  TerminalSize const size) {
  agent.runtime.cancel_archive_confirmation();
  dispatcher.cancel_pending_pane_close();
  agent.overlay.reset();
  services.clipboard.overlay.reset();
  services.ledger.overlay.reset();
  agent.pending_tray_launch = PendingTrayAgentLaunch{
      .provider = provider,
      .quoted = std::move(quoted),
  };
  if (trays.active_worktree_management_overlay() == nullptr) {
    static_cast<void>(dispatcher.dispatch(ToggleWorktreeOverlayCommand{}, size));
  }
  return true;
}

bool handle_agent_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, WorkspaceServices& services,
                                 std::string_view const payload, TerminalSize const size,
                                 ParentChannels const channels) {
  std::optional<BrowserAgentActionPayload> const parsed = parse_browser_agent_action(payload);
  if (!parsed.has_value()) {
    return false;
  }
  BrowserAgentActionPayload const& action = *parsed;

  ClipboardContext& clipboard = services.clipboard;
  AgentSessionTimestamp const now = current_agent_timestamp();
  std::string_view const kind = action.action;
  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;

  auto resolve_target_session_id = [&]() -> std::optional<AgentSessionId> {
    if (is_valid_agent_identifier(action.session_id)) {
      return AgentSessionId(action.session_id);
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
    services.discussion.manager.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    agent.pending_existing_session_quote.reset();
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
    } else {
      clipboard.overlay.reset();
      services.ledger.overlay.reset();
      trays.clear_active_worktree_management_overlay();
      std::optional<AgentPickerDiscussionTarget> initial_disc;
      if (std::optional<DiscussionId> const open_disc =
              services.discussion.manager.open_discussion_id();
          open_disc.has_value()) {
        initial_disc = AgentPickerDiscussionTarget{.discussion_id = open_disc->value()};
      }
      agent.overlay =
          AgentSessionOverlay::start(agent.fzf_executable, AgentPickerView::RECENT,
                                     services.discussion.queue.build_unified_picker_rows(
                                         agent.runtime, services.discussion.manager,
                                         AgentPickerView::RECENT, now.milliseconds_since_epoch()),
                                     size, std::nullopt, std::nullopt, initial_disc);
    }
    publish = true;
    redraw = true;
    sources_invalidated = true;
  } else if (kind == "quoteToExisting") {
    std::optional<QuotedPromptContext> resolved_quoted =
        resolve_editor_quoted_context(trays, services.ipc.get(), action, true);
    if (resolved_quoted.has_value()) {
      open_agent_picker_for_quote(trays, dispatcher, agent, services, std::move(*resolved_quoted),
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
        id.has_value() && !action.initial_prompt.empty()) {
      if (AgentSession const* const existing = agent.runtime.find(*id); existing != nullptr) {
        AgentSession const session = *existing;
        if (trays.has_pane(session.location.tray_key, session.location.pane_id)) {
          static_cast<void>(
              trays.focus_tray_pane(session.location.tray_key, session.location.pane_id));
          if (enqueue_pane_paste(trays, agent, clipboard,
                                 PanePasteRequest{
                                     .tray_key = session.location.tray_key,
                                     .pane_id = session.location.pane_id,
                                     .text = action.initial_prompt,
                                     .submit_enter_after = action.submit,
                                 })) {
            agent.runtime.record_pane_activity(session.location.tray_key, session.location.pane_id,
                                               now);
            agent.runtime.set_status_notice(
                std::string(action.submit ? "Sent quote to " : "Pasted quote into ") +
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
    services.discussion.manager.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (clipboard.overlay != nullptr) {
      clipboard.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (services.ledger.overlay != nullptr) {
      services.ledger.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    std::optional<DiscussionId> const open_disc = services.discussion.manager.open_discussion_id();
    bool acknowledged_current = false;
    if (!open_disc.has_value()) {
      acknowledged_current = agent.runtime.acknowledge_focused_pane(
          trays.active_id().key(), trays.active_focused_pane_id(), now);
    }
    if (acknowledged_current) {
      agent.runtime.clear_status_notice();
    } else {
      std::optional<QueueItemKey> current_key;
      if (open_disc.has_value()) {
        current_key = QueueItemKey{.kind = QueueItemKind::DISCUSSION, .id = open_disc->value()};
      } else if (AgentSession const* const active_agent = agent.runtime.find_active_for_pane(
                     trays.active_id().key(), trays.active_focused_pane_id());
                 active_agent != nullptr) {
        current_key =
            QueueItemKey{.kind = QueueItemKind::AGENT_SESSION, .id = active_agent->id.value()};
      }
      std::optional<QueueItemTarget> const target = services.discussion.queue.quick_jump_next(
          agent.runtime, services.discussion.manager, current_key);
      if (target.has_value()) {
        if (auto const* const disc_target = std::get_if<QueueDiscussionTarget>(&*target);
            disc_target != nullptr) {
          static_cast<void>(open_discussion_in_ui(trays, dispatcher, agent, services,
                                                  disc_target->discussion_id, channels));
          redraw = true;
        } else if (auto const* const pane_target = std::get_if<QueuePaneTarget>(&*target);
                   pane_target != nullptr) {
          services.discussion.manager.set_open_discussion(std::nullopt);
          FocusOrResumeResult const focused = focus_or_resume_session(
              pane_target->session_id, trays, agent, services, channels.view, open_disc.has_value());
          sources_invalidated = focused.sources_invalidated || sources_invalidated;
          redraw = true;
        }
      }
    }
    publish = true;
  } else if (kind == "launch") {
    std::optional<AgentProvider> const provider = parse_agent_provider_wire_name(action.provider);
    if (provider.has_value()) {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
      if (clipboard.overlay != nullptr) {
        clipboard.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      if (services.ledger.overlay != nullptr) {
        services.ledger.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      if (agent.overlay != nullptr) {
        agent.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      std::optional<QuotedPromptContext> resolved_quoted = resolve_editor_quoted_context(
          trays, services.ipc.get(), action, action.initial_prompt.empty());
      if (action.pick_tray) {
        static_cast<void>(open_tray_selector_for_agent(
            trays, dispatcher, agent, services, *provider, std::move(resolved_quoted), size));
        publish = true;
        redraw = true;
        sources_invalidated = true;
      } else {
        bool switched_ok = true;
        if (!action.target_tray_key.empty() && action.target_tray_key != trays.active_id().key()) {
          if (switch_to_tray_by_key(trays, action.target_tray_key)) {
            sources_invalidated = true;
            redraw = true;
          } else {
            agent.runtime.set_status_notice("Target tray is unavailable");
            switched_ok = false;
          }
        }
        if (switched_ok) {
          if (resolved_quoted.has_value() && action.initial_prompt.empty()) {
            send_open_prompt_composer_event(channels.view, *provider, trays.active_id(), services,
                                            *resolved_quoted);
          } else {
            std::optional<std::string> prompt =
                action.initial_prompt.empty() ? std::nullopt
                                              : std::optional<std::string>(action.initial_prompt);
            AgentLaunchProvenance provenance;
            if (!action.ledger_item_id.empty()) {
              provenance.ledger_item_id = action.ledger_item_id;
              provenance.spawned_by = "Ledger " + action.ledger_item_id;
            }
            AgentLaunchResult const launched =
                launch_agent_in_active_tray(trays, dispatcher, agent, services, *provider,
                                            std::move(prompt), channels, std::move(provenance));
            sources_invalidated = launched.sources_invalidated || sources_invalidated;
            redraw = launched.redraw || redraw;
            if (launched.launched && !action.ledger_item_id.empty() &&
                is_valid_ledger_item_id(action.ledger_item_id)) {
              static_cast<void>(services.ledger.manager.record_dispatch(
                  LedgerDispatchRecord{
                      .id = LedgerItemId(action.ledger_item_id),
                      .mode = LedgerDispatchMode::SINGLE_AGENT,
                      .provider = std::string(agent_provider_wire_name(*provider)),
                      .tray_key = launched.tray_key,
                      .session_id = launched.session_id.has_value()
                                        ? std::optional<std::string>(launched.session_id->value())
                                        : std::nullopt,
                  },
                  current_ledger_timestamp_ms()));
              send_ledger_snapshot_event(channels.view, services.ledger.manager);
            }
          }
        }
        publish = true;
      }
    }
  } else if (kind == "launchShell") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (clipboard.overlay != nullptr) {
      clipboard.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (services.ledger.overlay != nullptr) {
      services.ledger.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    bool const target_was_live =
        action.target_tray_key.empty() || trays.tray_snapshot(action.target_tray_key).has_value();
    bool switched_ok = true;
    if (!action.target_tray_key.empty() && action.target_tray_key != trays.active_id().key()) {
      if (switch_to_tray_by_key(trays, action.target_tray_key)) {
        sources_invalidated = true;
        redraw = true;
      } else {
        agent.runtime.set_status_notice("Target tray is unavailable");
        switched_ok = false;
      }
    }
    if (switched_ok) {
      std::string const active_tray_key = trays.active_id().key();
      PaneId target_pane = trays.active_focused_pane_id();
      if (target_was_live) {
        PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, target_pane);
        target_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
      }
      sources_invalidated = true;
      redraw = true;
      if (!action.initial_prompt.empty()) {
        publish_parent_status(trays, dispatcher, agent, services, channels.status);
        if (wait_for_pane_prompt_ready(trays, trays.active_id(), target_pane, channels.view)) {
          static_cast<void>(
              trays.write_pane_input(active_tray_key, target_pane, action.initial_prompt + "\r"));
        }
      }
    }
    publish = true;
  } else if (kind == "focusPane") {
    if (!action.tray_key.empty() && !action.panes.empty()) {
      if (std::optional<PaneId> const pane_id = PaneId::from_value(action.panes.front());
          pane_id.has_value()) {
        agent.runtime.cancel_archive_confirmation();
        dispatcher.cancel_pending_pane_close();
        if (clipboard.overlay != nullptr) {
          clipboard.overlay.reset();
          sources_invalidated = true;
        }
        if (services.ledger.overlay != nullptr) {
          services.ledger.overlay.reset();
          sources_invalidated = true;
        }
        if (agent.overlay != nullptr) {
          agent.overlay.reset();
          sources_invalidated = true;
        }
        if (trays.focus_tray_pane(action.tray_key, *pane_id)) {
          services.discussion.manager.set_open_discussion(std::nullopt);
          static_cast<void>(agent.runtime.acknowledge_focused_pane(action.tray_key, *pane_id, now));
          publish = true;
          redraw = true;
        }
      }
    }
  } else if (kind == "focus") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      bool const had_open_disc = services.discussion.manager.open_discussion_id().has_value();
      agent.runtime.cancel_archive_confirmation();
      services.discussion.manager.cancel_archive_confirmation();
      services.discussion.manager.set_open_discussion(std::nullopt);
      dispatcher.cancel_pending_pane_close();
      if (clipboard.overlay != nullptr) {
        clipboard.overlay.reset();
        sources_invalidated = true;
      }
      if (services.ledger.overlay != nullptr) {
        services.ledger.overlay.reset();
        sources_invalidated = true;
      }
      if (agent.overlay != nullptr) {
        agent.overlay.reset();
        sources_invalidated = true;
      }
      FocusOrResumeResult const focused = focus_or_resume_session(
          *id, trays, agent, services, channels.view, had_open_disc);
      sources_invalidated = focused.sources_invalidated || sources_invalidated;
      publish = true;
      redraw = true;
    } else if (agent.overlay != nullptr) {
      if (std::optional<std::string> const disc_id = agent.overlay->highlighted_discussion_id();
          disc_id.has_value() && is_valid_discussion_identifier(*disc_id)) {
        if (open_discussion_in_ui(trays, dispatcher, agent, services, DiscussionId(*disc_id),
                                  channels)) {
          sources_invalidated = true;
          publish = true;
          redraw = true;
        }
      }
    }
  } else if (kind == "togglePriority") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      QueueItemKey const key{.kind = QueueItemKind::AGENT_SESSION, .id = id->value()};
      if (services.discussion.queue.toggle_priority(key, agent.runtime,
                                                    services.discussion.manager)) {
        reload_agent_overlay_if_open(agent, services, id);
        publish = true;
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
    } else if (agent.overlay != nullptr) {
      if (std::optional<std::string> const disc_id = agent.overlay->highlighted_discussion_id();
          disc_id.has_value() && is_valid_discussion_identifier(*disc_id)) {
        QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = *disc_id};
        if (services.discussion.queue.toggle_priority(key, agent.runtime,
                                                      services.discussion.manager)) {
          reload_agent_overlay_if_open(agent, services, std::nullopt, disc_id);
          publish = true;
          redraw = true;
          sources_invalidated = true;
        }
      }
    }
  } else if (kind == "movePriority") {
    AgentPriorityDirection const direction =
        action.direction == "down" ? AgentPriorityDirection::DOWN : AgentPriorityDirection::UP;
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      QueueItemKey const key{.kind = QueueItemKind::AGENT_SESSION, .id = id->value()};
      if (services.discussion.queue.move_priority(key, direction, agent.runtime,
                                                  services.discussion.manager)) {
        reload_agent_overlay_if_open(agent, services, id);
        publish = true;
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
    } else if (agent.overlay != nullptr) {
      if (std::optional<std::string> const disc_id = agent.overlay->highlighted_discussion_id();
          disc_id.has_value() && is_valid_discussion_identifier(*disc_id)) {
        QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = *disc_id};
        if (services.discussion.queue.move_priority(key, direction, agent.runtime,
                                                    services.discussion.manager)) {
          reload_agent_overlay_if_open(agent, services, std::nullopt, disc_id);
          publish = true;
          redraw = true;
          sources_invalidated = true;
        }
      }
    }
  } else if (kind == "archive") {
    if (std::optional<AgentSessionId> const id = resolve_target_session_id(); id.has_value()) {
      services.discussion.manager.cancel_archive_confirmation();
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
        services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
        reload_agent_overlay_if_open(agent, services);
        redraw = redraw || agent.overlay != nullptr;
        sources_invalidated = sources_invalidated || agent.overlay != nullptr;
      }
      publish = outcome != AgentArchiveOutcome::NOT_FOUND;
    } else if (agent.overlay != nullptr) {
      if (std::optional<std::string> const disc_id = agent.overlay->highlighted_discussion_id();
          disc_id.has_value() && is_valid_discussion_identifier(*disc_id)) {
        agent.runtime.cancel_archive_confirmation();
        AgentArchiveOutcome const outcome = services.discussion.manager.request_archive(
            DiscussionId(*disc_id), current_discussion_timestamp());
        if (outcome == AgentArchiveOutcome::ARCHIVED) {
          services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
          reload_agent_overlay_if_open(agent, services);
          redraw = true;
          sources_invalidated = true;
        }
        publish = outcome != AgentArchiveOutcome::NOT_FOUND;
      }
    }
  } else if (kind == "confirmArchive") {
    if (agent.runtime.pending_archive_confirmation().has_value()) {
      bool target_valid = true;
      AgentArchiveConfirmationInput confirm_input{.confirmed = action.confirmed};
      if (!action.session_id.empty()) {
        if (!is_valid_agent_identifier(action.session_id)) {
          target_valid = false;
        } else {
          confirm_input.expected_id = AgentSessionId(action.session_id);
        }
      }
      if (action.confirmation_generation > 0U) {
        confirm_input.expected_generation = action.confirmation_generation;
      }
      if (!target_valid) {
        agent.runtime.set_status_notice("Archive confirmation requires matching agent target.");
        publish = true;
      } else {
        AgentArchiveResolution const resolved =
            agent.runtime.resolve_archive_confirmation(confirm_input, now);
        if (resolved.rejected) {
          agent.runtime.set_status_notice("Archive confirmation ignored: pending agent changed.");
        } else if (resolved.archived) {
          if (resolved.location_to_interrupt.has_value()) {
            ArchivePaneTeardownResult const teardown =
                close_or_stop_archived_session_pane(trays, agent, *resolved.location_to_interrupt);
            if (teardown.closed_pane) {
              sources_invalidated = true;
              redraw = true;
            }
          }
          services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
          reload_agent_overlay_if_open(agent, services);
          redraw = redraw || agent.overlay != nullptr;
          sources_invalidated = sources_invalidated || agent.overlay != nullptr;
        }
        publish = true;
      }
    }
  } else if (kind == "visibility") {
    agent.browser_document_visible = action.visible;
    agent.visible_tray_key = action.tray_key;
    agent.visible_panes.clear();
    for (std::uint64_t const raw_pane : action.panes) {
      if (std::optional<PaneId> const pane_id = PaneId::from_value(raw_pane); pane_id.has_value()) {
        agent.visible_panes.push_back(*pane_id);
      }
    }
    if (!action.visible && action.tray_key.empty() && action.panes.empty()) {
      agent.mobile_document_visible = false;
      agent.mobile_visible_tray_key.clear();
      agent.mobile_visible_pane.reset();
    }
  } else if (kind == "mobileVisibility") {
    std::optional<PaneId> focused_pane;
    if (action.visible && !action.tray_key.empty() && !action.panes.empty()) {
      focused_pane = PaneId::from_value(action.panes.front());
    }
    if (focused_pane.has_value()) {
      agent.mobile_document_visible = true;
      agent.mobile_visible_tray_key = action.tray_key;
      agent.mobile_visible_pane = *focused_pane;
      agent.mobile_visibility_expires_at =
          std::chrono::steady_clock::now() + std::chrono::seconds(35);
      std::array<PaneId, 1> const panes{*focused_pane};
      if (agent.runtime.report_visible_panes(action.tray_key, panes, now) > 0U) {
        reload_agent_overlay_if_open(agent, services);
        redraw = agent.overlay != nullptr;
        publish = true;
      }
    } else {
      agent.mobile_document_visible = false;
      agent.mobile_visible_tray_key.clear();
      agent.mobile_visible_pane.reset();
    }
  } else if (kind == "openTray") {
    std::string_view const target_key = !action.tray_key.empty()
                                            ? std::string_view(action.tray_key)
                                            : std::string_view(action.target_tray_key);
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (clipboard.overlay != nullptr) {
      clipboard.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (services.ledger.overlay != nullptr) {
      services.ledger.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (agent.overlay != nullptr) {
      agent.overlay.reset();
      sources_invalidated = true;
      redraw = true;
    }
    if (target_key.empty() || !switch_to_tray_by_key(trays, target_key)) {
      agent.runtime.set_status_notice("Target tray is unavailable");
    } else {
      static_cast<void>(agent.runtime.acknowledge_focused_pane(
          trays.active_id().key(), trays.active_focused_pane_id(), now));
      sources_invalidated = true;
      redraw = true;
    }
    publish = true;
  } else if (kind == "clearTray") {
    std::string_view const target_key = !action.tray_key.empty()
                                            ? std::string_view(action.tray_key)
                                            : std::string_view(action.target_tray_key);
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    std::optional<TrayId> const tray_id = parse_tray_id_from_key(trays, target_key);
    if (!tray_id.has_value() || !trays.has_tray(*tray_id)) {
      agent.runtime.set_status_notice("Tray has no in-session content");
      publish = true;
    } else {
      bool const destroyed = trays.destroy_tray(*tray_id);
      static_cast<void>(reconcile_closed_or_missing_panes(trays, agent, services));
      reload_agent_overlay_if_open(agent, services);
      if (WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
          overlay != nullptr) {
        overlay->refresh_worktree_picker();
      }
      agent.runtime.set_status_notice("Cleared " + format_tray_display_name(*tray_id, services));
      sources_invalidated = destroyed || sources_invalidated;
      redraw = true;
      publish = true;
    }
  } else if (kind == "removeTray") {
    std::string_view const target_key = !action.tray_key.empty()
                                            ? std::string_view(action.tray_key)
                                            : std::string_view(action.target_tray_key);
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    std::optional<TrayId> const tray_id = parse_tray_id_from_key(trays, target_key);
    if (!tray_id.has_value() || tray_id->kind() != TrayIdKind::WORKTREE) {
      agent.runtime.set_status_notice(
          "Only worktree trays can be deleted; use Clear for anonymous trays");
      publish = true;
    } else if (!services.protected_worktree_path.empty() &&
               tray_id->worktree_root() == services.protected_worktree_path) {
      agent.runtime.set_status_notice("Remove blocked: this worktree runs my-opiniated-editor");
      publish = true;
    } else {
      bool remove_blocked = false;
      std::optional<std::string> post_purge_error;
      try {
        WorktreeRemover(services.git_executable)
            .remove(WorktreeRemovalRequest{
                .registry_path = services.worktree_registry_path,
                .worktree_path = tray_id->worktree_root(),
                .protected_worktree_path = services.protected_worktree_path,
            });
      } catch (std::exception const& error) {
        std::error_code exists_error;
        bool const still_exists = std::filesystem::exists(tray_id->worktree_root(), exists_error);
        if (still_exists || exists_error != std::error_code{}) {
          agent.runtime.set_status_notice("Remove failed: " + std::string(error.what()));
          remove_blocked = true;
        } else {
          post_purge_error = "Remove failed: " + std::string(error.what());
        }
      }
      if (!remove_blocked) {
        bool const destroyed = trays.destroy_tray(*tray_id);
        std::string const removed_key = tray_id->key();
        static_cast<void>(reconcile_closed_or_missing_panes(trays, agent, services, removed_key));
        services.known_worktrees_mtime.reset();
        refresh_known_worktrees_if_changed(services);
        reload_agent_overlay_if_open(agent, services);
        if (WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
            overlay != nullptr) {
          overlay->refresh_worktree_picker();
        }
        agent.runtime.set_status_notice(
            post_purge_error.value_or("Deleted " + format_tray_display_name(*tray_id, services)));
        sources_invalidated = destroyed || sources_invalidated;
        redraw = true;
      }
      publish = true;
    }
  } else if (kind == "createTray") {
    std::string const repo_root_str = base::trim_ascii_whitespace(action.repository_root);
    std::string const branch = base::trim_ascii_whitespace(action.branch);
    if (repo_root_str.empty()) {
      agent.runtime.set_status_notice("Select a repository first");
    } else if (branch.empty()) {
      agent.runtime.set_status_notice("Branch name must not be empty");
    } else {
      TrayAgentSpawnResult const spawned = execute_tray_agent_spawn(
          trays, dispatcher, agent, services,
          TrayAgentSpawnRequest{
              .repository_root = repo_root_str,
              .branch = branch,
              .target_tray_key = {},
              .provider = action.provider,
              .dispatch_mode = LedgerDispatchMode::SINGLE_AGENT,
              .initial_prompt = action.initial_prompt,
              .ledger_item_id = action.ledger_item_id.empty()
                                    ? std::nullopt
                                    : std::optional<std::string>(action.ledger_item_id),
              .focus = true,
              .from_agent = false,
              .caller_provider = {},
              .caller_tray_key = {},
          },
          size, channels);
      if (!spawned.ok && !spawned.error.empty()) {
        agent.runtime.set_status_notice(spawned.error);
      }
      sources_invalidated = spawned.sources_invalidated || sources_invalidated;
      redraw = spawned.redraw || redraw;
    }
    publish = true;
  } else if (kind == "setRepositoryNickname") {
    std::string const repo_root_str = base::trim_ascii_whitespace(action.repository_root);
    std::string const raw_nickname = base::trim_ascii_whitespace(action.nickname);
    if (repo_root_str.empty()) {
      agent.runtime.set_status_notice("Select a repository first");
    } else if (services.worktree_registry_path.empty()) {
      agent.runtime.set_status_notice("Worktree registry is unavailable");
    } else {
      try {
        WorktreeRegistryStore(services.worktree_registry_path)
            .set_repository_nickname(std::filesystem::path(repo_root_str), raw_nickname);
        services.known_worktrees_mtime.reset();
        refresh_known_worktrees_if_changed(services);
        static_cast<void>(sync_agent_session_tray_labels(agent, services));
        reload_agent_overlay_if_open(agent);
        reload_ledger_overlay_if_open(services);
        if (WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
            overlay != nullptr) {
          overlay->refresh_worktree_picker();
          redraw = true;
        }
        std::string const repo_name =
            services.worktree_display.format_repository_name(std::filesystem::path(repo_root_str));
        agent.runtime.set_status_notice(raw_nickname.empty()
                                            ? ("Cleared nickname for " + repo_name)
                                            : ("Set repository nickname to " + raw_nickname));
      } catch (std::exception const& error) {
        agent.runtime.set_status_notice("Nickname update failed: " + std::string(error.what()));
      }
    }
    publish = true;
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

bool poll_pending_tray_provisions(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  std::span<pollfd const> const descriptors,
                                  std::span<base::FileDescriptor const> const polled_fds,
                                  ParentChannels const channels, bool const browser_pane_view) {
  if (services.pending_tray_provisions.empty()) {
    return false;
  }

  bool any_completed = false;
  std::size_t index = 0U;
  while (index < services.pending_tray_provisions.size()) {
    PendingTrayProvision& pending = services.pending_tray_provisions[index];
    if (pending.process == nullptr) {
      services.pending_tray_provisions.erase(services.pending_tray_provisions.begin() +
                                             static_cast<std::ptrdiff_t>(index));
      continue;
    }
    WorktreeOverlayProcess* const process = pending.process.get();
    std::optional<base::FileDescriptor> const current_fd = process->file_descriptor();
    bool should_read = descriptors.empty();
    if (!descriptors.empty() && current_fd.has_value()) {
      for (std::size_t fd_idx = 0U; fd_idx < polled_fds.size() && fd_idx < descriptors.size();
           ++fd_idx) {
        if (polled_fds[fd_idx].value() == current_fd->value()) {
          should_read = (descriptors[fd_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0;
          break;
        }
      }
    }
    if (should_read) {
      static_cast<void>(process->read_process_output());
    }
    if (!process->refresh_process_state()) {
      ++index;
      continue;
    }

    // Drain the finished process handle while keeping pending_tray_provisions populated during
    // any follow-up agent launch so intermediate status frames still show trayOperation running.
    std::unique_ptr<WorktreeOverlayProcess> finished_process = std::move(pending.process);
    std::string const branch = pending.branch;
    std::filesystem::path const worktree_path = pending.worktree_path;
    std::optional<AgentProvider> const launch_provider = pending.launch_provider;
    bool const launch_shell = pending.launch_shell;
    std::string const initial_prompt = pending.initial_prompt;
    bool const focus_on_complete = pending.focus_on_complete;
    AgentLaunchProvenance const provenance{
        .spawned_by = pending.spawned_by,
        .ledger_item_id = pending.ledger_item_id,
        .spawn_depth = pending.spawn_depth,
    };
    LedgerDispatchMode const dispatch_mode = pending.dispatch_mode;

    if (!finished_process->result_succeeded()) {
      std::string const error_message = last_non_empty_transcript_line(*finished_process)
                                            .value_or("Failed to create worktree " + branch);
      services.pending_tray_provisions.erase(services.pending_tray_provisions.begin() +
                                             static_cast<std::ptrdiff_t>(index));
      agent.runtime.set_status_notice(error_message);
      publish_parent_status(trays, dispatcher, agent, services, channels.status);
      any_completed = true;
      continue;
    }

    services.known_worktrees_mtime.reset();
    refresh_known_worktrees_if_changed(services);
    static_cast<void>(sync_agent_session_tray_labels(agent, services));
    if (focus_on_complete) {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
      services.clipboard.overlay.reset();
      services.ledger.overlay.reset();
      agent.overlay.reset();
    }

    std::optional<TraySnapshot> opened_tray;
    try {
      opened_tray = focus_on_complete ? trays.switch_to_worktree(worktree_path)
                                      : trays.open_worktree_in_background(worktree_path);
    } catch (std::exception const& error) {
      agent.runtime.set_status_notice("Worktree created but open failed: " +
                                      std::string(error.what()));
    }

    if (opened_tray.has_value()) {
      if (WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
          overlay != nullptr) {
        overlay->refresh_worktree_picker();
      }
      std::string const target_tray_key = opened_tray->id.key();
      if (dispatch_mode == LedgerDispatchMode::MULTI_AGENT_DISCUSSION) {
        TrayAgentSpawnRequest disc_req{
            .repository_root = {},
            .branch = branch,
            .target_tray_key = target_tray_key,
            .provider = {},
            .dispatch_mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
            .initial_prompt = initial_prompt,
            .ledger_item_id = provenance.ledger_item_id,
            .focus = focus_on_complete,
            .from_agent = false,
            .caller_provider = {},
            .caller_tray_key = {},
        };
        TrayAgentSpawnResult const disc_res = start_ledger_discussion(
            trays, dispatcher, agent, services, disc_req, target_tray_key, worktree_path, channels);
        if (!disc_res.ok && !disc_res.error.empty()) {
          agent.runtime.set_status_notice(disc_res.error);
        }
      } else if (launch_provider.has_value()) {
        std::optional<std::string> prompt =
            initial_prompt.empty() ? std::nullopt : std::optional<std::string>(initial_prompt);
        AgentLaunchResult const launched =
            launch_agent_in_tray(trays, dispatcher, agent, services, target_tray_key,
                                 *launch_provider, std::move(prompt), channels, provenance);
        if (launched.launched && provenance.ledger_item_id.has_value() &&
            is_valid_ledger_item_id(*provenance.ledger_item_id)) {
          static_cast<void>(services.ledger.manager.record_dispatch(
              LedgerDispatchRecord{
                  .id = LedgerItemId(*provenance.ledger_item_id),
                  .mode = dispatch_mode,
                  .provider = std::string(agent_provider_wire_name(*launch_provider)),
                  .tray_key = target_tray_key,
                  .session_id = launched.session_id.has_value()
                                    ? std::optional<std::string>(launched.session_id->value())
                                    : std::nullopt,
              },
              current_ledger_timestamp_ms()));
          send_ledger_snapshot_event(channels.view, services.ledger.manager);
        }
        if (launched.launched && !focus_on_complete) {
          std::string notice = "Spawned " +
                               std::string(agent_provider_display_name(*launch_provider)) + " in " +
                               format_tray_display_name(opened_tray->id, services);
          if (provenance.spawned_by.has_value()) {
            notice += " (via " + *provenance.spawned_by + ")";
          }
          agent.runtime.set_status_notice(std::move(notice));
        }
      } else if (launch_shell) {
        if (!initial_prompt.empty()) {
          publish_parent_status(trays, dispatcher, agent, services, channels.status);
          if (std::optional<PaneId> const target_pane = trays.tray_focused_pane_id(target_tray_key);
              target_pane.has_value() &&
              wait_for_pane_prompt_ready(trays, opened_tray->id, *target_pane, channels.view)) {
            static_cast<void>(
                trays.write_pane_input(target_tray_key, *target_pane, initial_prompt + "\r"));
          }
        }
        agent.runtime.set_status_notice("Created worktree " + branch);
      } else {
        agent.runtime.set_status_notice("Created worktree " + branch);
      }
    }

    services.pending_tray_provisions.erase(services.pending_tray_provisions.begin() +
                                           static_cast<std::ptrdiff_t>(index));
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
    if (focus_on_complete) {
      redraw_active_surface(trays, agent, services, browser_pane_view);
    }
    any_completed = true;
  }
  return any_completed;
}

}  // namespace moe::parent
