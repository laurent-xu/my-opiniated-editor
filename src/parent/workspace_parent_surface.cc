#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_picker_preview.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_overlay.h"
#include "src/parent/agent/agent_session_picker_model.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/agent/osc_program_status_parser.h"
#include "src/parent/clipboard/clipboard_overlay.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/ledger/ledger_overlay.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/search/file_search_runner.h"
#include "src/parent/status/parent_status.h"
#include "src/parent/status/parent_status_serializer.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/workspace_parent_wire.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/parent/worktree/worktree_candidate_finder.h"

namespace moe::parent {

using base::TerminalSize;

namespace {

TerminalSize sanitized_terminal_size(winsize const window_size) {
  if (window_size.ws_row == 0 || window_size.ws_col == 0) {
    return DEFAULT_TERMINAL_SIZE;
  }
  return {.rows = static_cast<int>(window_size.ws_row),
          .cols = static_cast<int>(window_size.ws_col)};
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
  if (services.ledger.overlay != nullptr) {
    return ParentOverlayKind::LEDGER_PICKER;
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

std::string truncate_utf8_preview(std::string_view const text, std::size_t const max_bytes) {
  if (text.size() <= max_bytes) {
    return std::string(text);
  }
  if (max_bytes <= 3U) {
    std::string dots(max_bytes, '.');
    return dots;
  }
  std::size_t limit = max_bytes - 3U;
  while (limit > 0U && (static_cast<unsigned char>(text[limit]) & 0xC0U) == 0x80U) {
    --limit;
  }
  std::string out(text.substr(0U, limit));
  out.append("...");
  return out;
}

AgentQueueStatus build_agent_queue_status(TrayManager const& trays, AgentContext const& agent,
                                          WorkspaceServices const& services) {
  constexpr std::size_t MAX_QUEUE_TOPIC_PREVIEW_BYTES = 240U;
  constexpr std::size_t MAX_QUEUE_NOTICE_BYTES = 512U;
  AgentSessionTimestamp const now = current_agent_timestamp();
  std::int64_t const now_ms = now.milliseconds_since_epoch();
  std::optional<std::filesystem::path> const active_ws = resolve_tray_workspace_directory(trays);
  std::optional<std::string> const& disc_notice = services.discussion.manager.status_notice();
  std::optional<std::string> const& agent_notice = agent.runtime.status_notice();
  std::optional<std::string> combined_notice;
  if (disc_notice.has_value() && agent_notice.has_value()) {
    combined_notice = services.discussion.manager.status_notice_updated_at() >
                              agent.runtime.status_notice_updated_at()
                          ? disc_notice
                          : agent_notice;
  } else if (disc_notice.has_value()) {
    combined_notice = disc_notice;
  } else if (agent_notice.has_value()) {
    combined_notice = agent_notice;
  }
  if (combined_notice.has_value()) {
    combined_notice = truncate_utf8_preview(*combined_notice, MAX_QUEUE_NOTICE_BYTES);
  }
  std::optional<DiscussionPendingArchive> const& pending_archive =
      services.discussion.manager.pending_archive_details();
  std::size_t const archived_discussions =
      services.discussion.manager.archived_discussions().size();
  std::optional<std::string> pending_archive_discussion_topic;
  if (pending_archive.has_value()) {
    if (Discussion const* const pending_disc =
            services.discussion.manager.find(pending_archive->id);
        pending_disc != nullptr) {
      pending_archive_discussion_topic = truncate_utf8_preview(pending_disc->topic, 120U);
    }
  }
  AgentQueueStatus status{
      .side_pane_open = agent.runtime.side_pane_open(),
      .counts = UnifiedQueueCoordinator::compute_attention_counts(agent.runtime,
                                                                  services.discussion.manager),
      .archived_count = agent.runtime.ordered_archived_sessions().size() + archived_discussions,
      .notice = std::move(combined_notice),
      .pending_archive_session_id =
          agent.runtime.pending_archive_confirmation().has_value()
              ? std::optional<std::string>(agent.runtime.pending_archive_confirmation()->value())
              : std::nullopt,
      .pending_archive_session_generation = agent.runtime.pending_archive_confirmation_generation(),
      .picker_view =
          agent.overlay == nullptr
              ? std::nullopt
              : std::optional<std::string>(
                    agent.overlay->view() == AgentPickerView::RECENT ? "recent" : "archive"),
      .picker_mode = (agent.overlay != nullptr && agent.pending_existing_session_quote.has_value())
                         ? std::optional<std::string>("sendQuote")
                         : std::nullopt,
      .sessions = {},
      .open_discussion_id = services.discussion.manager.open_discussion_id().has_value()
                                ? std::optional<std::string>(
                                      services.discussion.manager.open_discussion_id()->value())
                                : std::nullopt,
      .pending_archive_discussion_id = pending_archive.has_value()
                                           ? std::optional<std::string>(pending_archive->id.value())
                                           : std::nullopt,
      .pending_archive_discussion_generation =
          pending_archive.has_value() ? std::optional<std::uint64_t>(pending_archive->generation)
                                      : std::nullopt,
      .pending_archive_discussion_topic = std::move(pending_archive_discussion_topic),
      .archived_discussions_count = archived_discussions,
      .active_workspace_path = (active_ws.has_value() && !active_ws->empty())
                                   ? std::optional<std::string>(active_ws->string())
                                   : std::nullopt,
      .active_workspace_is_git = (active_ws.has_value() && !active_ws->empty())
                                     ? std::optional<bool>(detect_git_repository(*active_ws))
                                     : std::nullopt,
  };

  std::vector<ProjectedQueueRow> const projected =
      services.discussion.queue.project_active_queue(agent.runtime, services.discussion.manager);
  status.sessions.reserve(projected.size());
  for (ProjectedQueueRow const& row : projected) {
    if (row.kind == QueueItemKind::AGENT_SESSION && row.agent_session != nullptr) {
      AgentSession const* const session = row.agent_session;
      std::string resolved_tray_label =
          services.worktree_display.format_tray_key_label(session->location.tray_key);
      if (resolved_tray_label.empty()) {
        resolved_tray_label = session->location.tray_label;
      }
      status.sessions.push_back(AgentQueueStatusItem{
          .id = session->id.value(),
          .provider = session->provider,
          .state = session->state,
          .needs_action_reason = session->needs_action_reason,
          .priority_rank = row.priority_rank,
          .tray_key = session->location.tray_key,
          .tray_label = std::move(resolved_tray_label),
          .pane_id = session->location.pane_id,
          .age_label = format_agent_relative_age_ms(
              now_ms - session->last_activity_at.milliseconds_since_epoch()),
          .resumable = session->provider_session_id.has_value(),
          .prompt_snippet = session->prompt_snippet,
          .spawned_by = session->spawned_by,
          .ledger_item_id = session->ledger_item_id,
      });
    } else if (row.kind == QueueItemKind::DISCUSSION && row.discussion != nullptr) {
      Discussion const* const disc = row.discussion;
      DiscussionQueueStatusSummary summary;
      summary.topic = truncate_utf8_preview(disc->topic, MAX_QUEUE_TOPIC_PREVIEW_BYTES);
      summary.mode = std::string(discussion_mode_wire_name(disc->mode));
      if (disc->manager_provider.has_value()) {
        summary.manager_provider = std::string(agent_provider_wire_name(*disc->manager_provider));
        summary.manager_provider_label =
            std::string(agent_provider_display_name(*disc->manager_provider));
      }
      summary.resolution_status =
          std::string(discussion_resolution_wire_name(disc->resolution_status));
      summary.resolution_label =
          std::string(discussion_resolution_status_label(disc->resolution_status));
      if (disc->needs_action_reason.has_value()) {
        summary.reason =
            std::string(discussion_needs_action_reason_label(*disc->needs_action_reason));
      }
      summary.turn_count = static_cast<std::uint32_t>(disc->turns.size());
      summary.burst_number = disc->burst_number;
      summary.summary_revision = disc->summary_revision;
      summary.workspace_path = disc->location.workspace_path.string();
      summary.is_git_repository = disc->location.is_git_repository;
      summary.paused = disc->paused;
      summary.open_decision_count = disc->batched_user_decisions.size();
      for (AgentProvider const participant : disc->participants) {
        summary.participants.emplace_back(agent_provider_wire_name(participant));
        summary.participant_labels.emplace_back(agent_provider_display_name(participant));
      }
      if (disc->bound_implementer_session_id.has_value()) {
        summary.bound_implementer_session_id = disc->bound_implementer_session_id->value();
      }
      if (disc->bound_implementer_provider.has_value()) {
        summary.bound_implementer_provider =
            std::string(agent_provider_wire_name(*disc->bound_implementer_provider));
      }

      std::string resolved_disc_label =
          services.worktree_display.format_tray_key_label(disc->location.tray_key);
      if (resolved_disc_label.empty()) {
        resolved_disc_label = disc->location.tray_label;
      }
      AgentQueueStatusItem item;
      item.id = disc->id.value();
      item.state = disc->state;
      item.priority_rank = row.priority_rank;
      item.tray_key = disc->location.tray_key;
      item.tray_label = std::move(resolved_disc_label);
      item.age_label =
          format_agent_relative_age_ms(now_ms - disc->last_activity_at.milliseconds_since_epoch());
      item.ledger_item_id = disc->ledger_item_id;
      item.discussion = std::move(summary);
      status.sessions.push_back(std::move(item));
    }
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

std::vector<TrayChoiceStatus> build_available_trays(TrayManager const& trays,
                                                    WorkspaceServices const& services) {
  std::vector<TrayChoiceStatus> result;
  std::set<std::string> seen;
  TrayId const active_id = trays.active_id();
  auto const is_protected_worktree = [&services](TrayId const& id) {
    return id.kind() == TrayIdKind::WORKTREE && !services.protected_worktree_path.empty() &&
           id.worktree_root() == services.protected_worktree_path;
  };

  for (TraySnapshot const& snapshot : trays.tray_snapshots()) {
    std::string const key = snapshot.id.key();
    if (!seen.insert(key).second) {
      continue;
    }
    result.push_back(TrayChoiceStatus{
        .key = key,
        .label = format_tray_display_name(snapshot.id, services),
        .kind = snapshot.id.kind() == TrayIdKind::WORKTREE ? "worktree" : "anonymous",
        .active = snapshot.id == active_id,
        .live = true,
        .available = true,
        .protected_tray = is_protected_worktree(snapshot.id),
    });
  }

  for (std::filesystem::path const& worktree_path : services.known_worktrees) {
    TrayId const tray_id = TrayId::worktree(worktree_path);
    std::string const key = tray_id.key();
    if (!seen.insert(key).second) {
      continue;
    }
    result.push_back(TrayChoiceStatus{
        .key = key,
        .label = format_tray_display_name(tray_id, services),
        .kind = "worktree",
        .active = tray_id == active_id,
        .live = false,
        .available = true,
        .protected_tray = is_protected_worktree(tray_id),
    });
  }

  for (std::filesystem::path const& worktree_path : services.tracked_worktrees) {
    TrayId const tray_id = TrayId::worktree(worktree_path);
    std::string const key = tray_id.key();
    if (!seen.insert(key).second) {
      continue;
    }
    result.push_back(TrayChoiceStatus{
        .key = key,
        .label = format_tray_display_name(tray_id, services),
        .kind = "worktree",
        .active = tray_id == active_id,
        .live = false,
        .available = false,
        .protected_tray = is_protected_worktree(tray_id),
    });
  }

  for (int index = 1; index <= TrayNumber::MAX_VALUE; ++index) {
    std::optional<TrayNumber> const number = TrayNumber::from_int(index);
    if (!number.has_value()) {
      continue;
    }
    TrayId const tray_id = TrayId::anonymous(*number);
    std::string const key = tray_id.key();
    if (!seen.insert(key).second) {
      continue;
    }
    result.push_back(TrayChoiceStatus{
        .key = key,
        .label = format_tray_display_name(tray_id, services),
        .kind = "anonymous",
        .active = tray_id == active_id,
        .live = false,
        .available = true,
        .protected_tray = false,
    });
  }
  return result;
}

std::vector<LivePaneStatus> build_live_panes(TrayManager const& trays,
                                             AgentQueueStatus const& queue_status,
                                             WorkspaceServices const& services) {
  std::vector<LivePaneStatus> result;
  TrayId const active_id = trays.active_id();
  PaneId const active_focused = trays.active_focused_pane_id();
  std::map<std::string, std::size_t> tray_rank;
  std::vector<TraySnapshot> const snapshots = trays.tray_snapshots();
  for (std::size_t index = 0U; index < snapshots.size(); ++index) {
    tray_rank.emplace(snapshots[index].id.key(), index);
  }

  for (TrayPaneOutputSource const& source : trays.output_sources()) {
    std::string const tray_key = source.tray_id.key();
    bool const is_active_tray = source.tray_id == active_id;
    std::optional<std::string> agent_session_id;
    for (AgentQueueStatusItem const& item : queue_status.sessions) {
      if (!item.discussion.has_value() && item.pane_id.has_value() &&
          item.state != AgentSessionState::CLOSED && item.state != AgentSessionState::ARCHIVED &&
          item.tray_key == tray_key && *item.pane_id == source.pane_id) {
        agent_session_id = item.id;
        break;
      }
    }
    result.push_back(LivePaneStatus{
        .tray_key = tray_key,
        .tray_label = format_tray_display_name(source.tray_id, services),
        .pane_id = source.pane_id,
        .active_tray = is_active_tray,
        .focused = is_active_tray && source.pane_id == active_focused,
        .busy = trays.pane_has_foreground_process(tray_key, source.pane_id),
        .agent_session_id = std::move(agent_session_id),
    });
  }

  std::ranges::sort(result, [&tray_rank](LivePaneStatus const& lhs, LivePaneStatus const& rhs) {
    if (lhs.active_tray != rhs.active_tray) {
      return lhs.active_tray;
    }
    auto const lhs_it = tray_rank.find(lhs.tray_key);
    auto const rhs_it = tray_rank.find(rhs.tray_key);
    std::size_t const lhs_rank = lhs_it == tray_rank.end() ? tray_rank.size() : lhs_it->second;
    std::size_t const rhs_rank = rhs_it == tray_rank.end() ? tray_rank.size() : rhs_it->second;
    if (lhs_rank != rhs_rank) {
      return lhs_rank < rhs_rank;
    }
    return lhs.pane_id.value() < rhs.pane_id.value();
  });
  return result;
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

void send_optional_ui_event(std::optional<base::FileDescriptor> const view_descriptor,
                            std::optional<std::string> const& json) {
  if (json.has_value()) {
    send_ui_event(view_descriptor, *json);
  }
}

void send_clipboard_sync(std::optional<base::FileDescriptor> const view_descriptor,
                         ClipboardEntry const& entry, std::string_view const source_label) {
  if (!view_descriptor.has_value()) {
    return;
  }
  std::optional<std::string> const json = serialize_clipboard_sync_payload(entry, source_label);
  if (!json.has_value()) {
    return;
  }
  if (json->size() + 1U > MAX_PANE_VIEW_FRAME_SIZE) {
    std::cerr << "workspace_parent: skipping browser clipboard sync for oversized JSON payload ("
              << json->size() << " bytes)\n";
    return;
  }
  try {
    write_all(*view_descriptor, encode_pane_view_frame(PaneViewClipboardSync{.payload = *json}));
  } catch (std::invalid_argument const& error) {
    std::cerr << "workspace_parent: failed to encode clipboard sync frame: " << error.what()
              << '\n';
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

}  // namespace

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

std::filesystem::path current_parent_executable() {
  std::error_code error;
  std::filesystem::path const executable = std::filesystem::read_symlink("/proc/self/exe", error);
  if (error != std::error_code{}) {
    throw std::filesystem::filesystem_error("resolve workspace parent executable", "/proc/self/exe",
                                            error);
  }
  return executable;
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

void send_open_prompt_composer_event(std::optional<base::FileDescriptor> const view_descriptor,
                                     AgentProvider const provider, TrayId const& tray_id,
                                     WorkspaceServices const& services,
                                     QuotedPromptContext const& quoted) {
  if (!view_descriptor.has_value()) {
    return;
  }
  std::string const tray_label = format_tray_display_name(tray_id, services);
  send_optional_ui_event(
      view_descriptor, serialize_open_prompt_composer_event(provider, tray_id, quoted, tray_label));
}

void send_open_existing_session_composer_event(
    std::optional<base::FileDescriptor> const view_descriptor, AgentSession const& session,
    QuotedPromptContext const& quoted, bool const resuming) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor,
                         serialize_open_existing_session_composer_event(session, quoted, resuming));
}

void send_file_search_results_event(std::optional<base::FileDescriptor> const view_descriptor,
                                    FileSearchResponse const& resp) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_file_search_results_event(resp));
}

void send_file_search_preview_event(std::optional<base::FileDescriptor> const view_descriptor,
                                    std::uint64_t const preview_id,
                                    FilePreviewResponse const& preview) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_file_search_preview_event(preview_id, preview));
}

void send_selection_search_paste_event(std::optional<base::FileDescriptor> const view_descriptor,
                                       std::string_view const text) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_selection_search_paste_event(text));
}

void send_selection_search_edit_result_event(
    std::optional<base::FileDescriptor> const view_descriptor,
    std::optional<std::string> const& edited_text) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor,
                         serialize_selection_search_edit_result_event(edited_text));
}

void send_selection_search_history_event(std::optional<base::FileDescriptor> const view_descriptor,
                                         std::vector<std::string> const& entries) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_selection_search_history_event(entries));
}

void send_selection_search_history_picked_event(
    std::optional<base::FileDescriptor> const view_descriptor, std::string_view const text) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_selection_search_history_picked_event(text));
}

void send_host_resources_event(std::optional<base::FileDescriptor> const view_descriptor,
                               HostResourcesStatus const& usage) {
  if (!view_descriptor.has_value() || !usage.has_any()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_host_resources_event(usage));
}

void send_pane_resized_event(std::optional<base::FileDescriptor> const view_descriptor,
                             std::string_view const tray_key, PaneId const pane_id,
                             TerminalSize const size) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_pane_resized_event(tray_key, pane_id, size));
}

void send_ledger_snapshot_event(std::optional<base::FileDescriptor> const view_descriptor,
                                LedgerManager const& ledger) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_ledger_snapshot_json(
                                              ledger.revision(), ledger.counts(), ledger.items()));
}

void send_open_ledger_dispatch_event(std::optional<base::FileDescriptor> const view_descriptor,
                                     std::string_view const item_id) {
  if (!view_descriptor.has_value() || item_id.empty()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_open_ledger_dispatch_event(item_id));
}

void send_open_discussion_event(std::optional<base::FileDescriptor> const view_descriptor,
                                DiscussionId const& discussion_id,
                                std::optional<QuotedPromptContext> const& quoted) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor, serialize_open_discussion_event(discussion_id, quoted));
}

void send_discussion_detail_event(std::optional<base::FileDescriptor> const view_descriptor,
                                  Discussion const& discussion,
                                  UnifiedQueueCoordinator const& queue,
                                  AgentSessionRuntime const& agent_runtime,
                                  std::optional<DiscussionLiveProgress> const& live_progress) {
  if (!view_descriptor.has_value()) {
    return;
  }
  bool has_live_implementer = false;
  if (discussion.bound_implementer_session_id.has_value()) {
    if (AgentSession const* const bound =
            agent_runtime.find(*discussion.bound_implementer_session_id);
        bound != nullptr && bound->state != AgentSessionState::ARCHIVED &&
        bound->state != AgentSessionState::CLOSED) {
      has_live_implementer = true;
    }
  }
  QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = discussion.id.value()};
  send_optional_ui_event(
      view_descriptor,
      serialize_discussion_detail_event(discussion, queue.priority_rank(key), has_live_implementer,
                                        static_cast<std::size_t>(60U) * 1024U, live_progress));
}

void send_discussion_progress_event(std::optional<base::FileDescriptor> const view_descriptor,
                                    Discussion const& discussion,
                                    DiscussionLiveProgress const& progress) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor,
                         serialize_discussion_progress_event(discussion, progress));
}

void send_discussion_decisions_page_event(std::optional<base::FileDescriptor> const view_descriptor,
                                          Discussion const& discussion,
                                          DiscussionDecisionsPageRequest const& request) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor,
                         serialize_discussion_decisions_page_event(discussion, request));
}

void send_discussion_handoff_prompt_page_event(
    std::optional<base::FileDescriptor> const view_descriptor, Discussion const& discussion,
    DiscussionHandoffPromptPageRequest const& request) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor,
                         serialize_discussion_handoff_prompt_page_event(discussion, request));
}

void send_discussion_transcript_page_event(
    std::optional<base::FileDescriptor> const view_descriptor, DiscussionTranscriptPage const& page,
    std::string_view const request_id) {
  if (!view_descriptor.has_value()) {
    return;
  }
  send_optional_ui_event(view_descriptor,
                         serialize_discussion_transcript_page_event(page, request_id));
}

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

std::string format_tray_display_name(TrayId const& tray_id, WorkspaceServices const& services) {
  return services.worktree_display.format_tray_label(tray_id);
}

bool sync_agent_session_tray_labels(AgentContext& agent, WorkspaceServices const& services) {
  return agent.runtime.update_tray_labels([&services](std::string_view const tray_key) {
    return services.worktree_display.format_tray_key_label(tray_key);
  }) > 0U;
}

bool refresh_live_worktree_branches_if_changed(TrayManager const& trays,
                                               WorkspaceServices& services) {
  std::map<std::filesystem::path, std::string> current_branches;
  for (TraySnapshot const& snapshot : trays.tray_snapshots()) {
    if (snapshot.id.kind() != TrayIdKind::WORKTREE) {
      continue;
    }
    if (std::optional<std::string> branch =
            read_worktree_branch_from_git_dir(snapshot.id.worktree_root());
        branch.has_value() && !branch->empty()) {
      current_branches.emplace(snapshot.id.worktree_root(), std::move(*branch));
    }
  }
  if (current_branches == services.known_live_worktree_branches) {
    return false;
  }
  services.known_live_worktree_branches = std::move(current_branches);
  return true;
}

bool refresh_known_worktrees_if_changed(WorkspaceServices& services) {
  if (services.worktree_registry_path.empty() || services.git_executable.empty()) {
    return false;
  }
  std::error_code error;
  std::filesystem::file_time_type const mtime =
      std::filesystem::last_write_time(services.worktree_registry_path, error);
  if (error != std::error_code{}) {
    bool const had_any = services.known_worktrees_mtime.has_value() ||
                         !services.known_repositories.empty() ||
                         !services.known_worktrees.empty() || !services.tracked_worktrees.empty();
    services.known_worktrees_mtime.reset();
    services.known_repositories.clear();
    services.known_worktrees.clear();
    services.tracked_worktrees.clear();
    services.worktree_display = WorktreeDisplayIndex{};
    return had_any;
  }
  if (services.known_worktrees_mtime.has_value() && *services.known_worktrees_mtime == mtime) {
    return false;
  }
  services.known_worktrees_mtime = mtime;
  services.known_repositories.clear();
  services.known_worktrees.clear();
  services.tracked_worktrees.clear();
  services.worktree_display = WorktreeDisplayIndex{};
  try {
    persistence::WorktreeRegistry const registry =
        WorktreeRegistryStore(services.worktree_registry_path).load();
    for (persistence::Repository const& repository : registry.repositories()) {
      services.known_repositories.emplace_back(repository.root_path());
      for (persistence::Worktree const& worktree : repository.worktrees()) {
        services.tracked_worktrees.emplace_back(worktree.path());
      }
    }
    WorktreeCandidateFinder const finder(services.git_executable);
    std::vector<AvailableWorktree> const detailed =
        finder.find_available_details(services.worktree_registry_path);
    std::map<std::filesystem::path, std::string> branch_map;
    services.known_worktrees.reserve(detailed.size());
    for (AvailableWorktree const& entry : detailed) {
      services.known_worktrees.push_back(entry.path);
      if (entry.branch.has_value() && !entry.branch->empty()) {
        branch_map.emplace(entry.path, *entry.branch);
      }
    }
    services.worktree_display = WorktreeDisplayIndex::build(registry, std::move(branch_map));
  } catch (std::exception const&) {
    services.known_repositories.clear();
    services.known_worktrees.clear();
    services.tracked_worktrees.clear();
    services.worktree_display = WorktreeDisplayIndex{};
  }
  return true;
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
       services.ledger.overlay == nullptr && services.search_editor_overlay == nullptr &&
       services.search_history_overlay == nullptr)
          ? trays.active_worktree_management_overlay()
          : nullptr;
  std::optional<int> overlay_start_row;
  if (services.search_history_overlay != nullptr) {
    overlay_start_row = services.search_history_overlay->available_region_above().rows;
  } else if (clipboard.overlay != nullptr) {
    overlay_start_row = clipboard.overlay->opaque_region_start_row();
  } else if (services.ledger.overlay != nullptr) {
    overlay_start_row = services.ledger.overlay->opaque_region_start_row();
  } else if (agent.overlay != nullptr) {
    overlay_start_row = agent.overlay->available_region_above().rows;
  } else if (worktree_overlay != nullptr) {
    overlay_start_row = worktree_overlay->opaque_region_start_row();
  }
  AgentQueueStatus queue_status = build_agent_queue_status(trays, agent, services);
  std::vector<LivePaneStatus> live_panes = build_live_panes(trays, queue_status, services);
  HostResourcesStatus const& host_usage = services.host_resources.latest();
  std::optional<HostResourcesStatus> const host_resources =
      host_usage.has_any() ? std::optional<HostResourcesStatus>(host_usage) : std::nullopt;
  std::vector<std::string> repository_paths;
  repository_paths.reserve(services.known_repositories.size());
  for (std::filesystem::path const& repo : services.known_repositories) {
    repository_paths.push_back(repo.string());
  }
  std::optional<TrayOperationStatus> tray_operation;
  if (!services.pending_tray_provisions.empty()) {
    PendingTrayProvision const& first_provision = services.pending_tray_provisions.front();
    tray_operation = TrayOperationStatus{
        .state = "running",
        .branch = first_provision.branch,
        .repository_root = first_provision.repository_root.string(),
    };
  }
  LedgerCounts const ledger_counts = services.ledger.manager.counts();
  LedgerSidePaneStatus const ledger_status{
      .open = services.ledger.manager.side_pane_open(),
      .open_count = ledger_counts.open,
      .in_progress_count = ledger_counts.in_progress,
      .done_count = ledger_counts.done,
      .archived_count = ledger_counts.archived,
      .revision = services.ledger.manager.revision(),
      .picker_view = services.ledger.overlay == nullptr
                         ? std::nullopt
                         : std::optional<std::string>(
                               ledger_picker_view_wire_name(services.ledger.overlay->view())),
      .notice = services.ledger.manager.notice(),
  };
  ParentStatus status{
      .command_mode = dispatcher.command_mode(),
      .active_tray = trays.active_id(),
      .active_tray_label = format_tray_display_name(trays.active_id(), services),
      .overlay = active_overlay_kind(trays, agent, services),
      .worktree_overlay_start_row = overlay_start_row,
      .worktree_overlay_controls = worktree_controls(trays, worktree_overlay),
      .pane_mode =
          dispatcher.pane_close_pending() ? ParentPaneMode::CLOSE_CONFIRM : active_pane_mode(trays),
      .pane_selected_nodes = active_pane_selected_nodes(trays),
      .agent_queue = std::move(queue_status),
      .clipboard = build_clipboard_status(clipboard),
      .worktree_launch_provider =
          (worktree_overlay != nullptr && agent.pending_tray_launch.has_value())
              ? std::optional<std::string>(
                    agent_provider_display_name(agent.pending_tray_launch->provider))
              : std::nullopt,
      .file_search = build_file_search_status(trays, services.file_search),
      .ledger = ledger_status,
      .trays = build_available_trays(trays, services),
      .panes = std::move(live_panes),
      .repositories = std::move(repository_paths),
      .repository_nicknames = services.worktree_display.repository_nicknames(),
      .tray_operation = std::move(tray_operation),
      .host_resources = host_resources,
  };

  TrayId displayed_tray_id = trays.active_id();
  PaneLayout const* displayed_layout = &trays.active_pane_layout();
  PaneId displayed_focused_pane = trays.active_focused_pane_id();
  bool displayed_maximized = trays.active_focused_pane_is_maximized();
  bool using_active_tray_decorations = true;

  if (services.search_editor_overlay == nullptr && services.search_history_overlay == nullptr &&
      clipboard.overlay == nullptr && services.ledger.overlay == nullptr) {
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
  std::string message = serialize_parent_status_bounded(std::move(status), pane_view);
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
  if (services.ledger.overlay != nullptr) {
    services.ledger.overlay->write_input(bytes);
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
  if (services.ledger.overlay != nullptr) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
    write_all(PARENT_OUTPUT_DESCRIPTOR, services.ledger.overlay->redraw_output());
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

void redraw_overlay_if_active(TrayManager& trays, ParentCommandDispatcher const& command_dispatcher,
                              AgentContext& agent, WorkspaceServices& services,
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
  if (services.ledger.overlay != nullptr) {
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
  bool registry_changed = false;
  if (overlay->take_registry_mutated()) {
    services.known_worktrees_mtime.reset();
    refresh_known_worktrees_if_changed(services);
    if (sync_agent_session_tray_labels(agent, services)) {
      reload_agent_overlay_if_open(agent, services);
    }
    reload_ledger_overlay_if_open(services);
    registry_changed = true;
  }
  if (overlay->take_full_redraw_request()) {
    if (!status_published || registry_changed) {
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    }
    redraw_active_surface(trays, agent, services, browser_pane_view);
  } else {
    if (registry_changed) {
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    }
    write_all(PARENT_OUTPUT_DESCRIPTOR,
              browser_pane_view ? overlay->redraw_output()
                                : trays.active_worktree_management_overlay_redraw_output(true));
  }
}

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
  std::optional<AgentSessionId> completed_turn_session_id;
  if (!output->empty()) {
    AgentSessionTimestamp const now = current_agent_timestamp();
    if (trays.pane_has_foreground_process(tray_key, source.pane_id)) {
      agent.runtime.record_pane_activity(tray_key, source.pane_id, now);
    }
    OscProgramStatusParser& parser = agent.pane_status_parsers[{tray_key, source.pane_id}];
    std::vector<OscProgramStatusEvent> const status_events = parser.feed(*output);
    if (!status_events.empty()) {
      for (OscProgramStatusEvent const& event : status_events) {
        std::optional<AgentSessionId> active_working_id;
        if (event.state == OscProgramState::DONE || event.state == OscProgramState::IDLE ||
            event.state == OscProgramState::CLEAR) {
          if (AgentSession const* const active =
                  agent.runtime.find_active_for_pane(tray_key, source.pane_id);
              active != nullptr && active->state == AgentSessionState::WORKING) {
            active_working_id = active->id;
          }
        }
        bool const transitioned = agent.runtime.handle_program_status(
            tray_key, source.pane_id, event, /*pane_visible=*/false, now);
        agent_state_changed = transitioned || agent_state_changed;
        if (transitioned && active_working_id.has_value()) {
          completed_turn_session_id = std::move(active_working_id);
        }
      }
    }
  }
  TrayOutputDrawResult const draw_result{
      .completed_turn_session_id = std::move(completed_turn_session_id),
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
      clipboard.overlay != nullptr || services.ledger.overlay != nullptr) {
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
  if (services.ledger.overlay != nullptr) {
    services.ledger.overlay->resize(current_size);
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

}  // namespace moe::parent
