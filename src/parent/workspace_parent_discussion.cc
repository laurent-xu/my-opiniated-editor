#include <algorithm>
#include <charconv>
#include <exception>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_id.h"
#include "src/parent/discussion/discussion_manager.h"
#include "src/parent/discussion/discussion_queue_projection.h"
#include "src/parent/ledger/ledger_types.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_number.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/workspace_parent_wire.h"

namespace moe::parent {
namespace {

std::optional<AgentProvider> parse_discussion_provider(std::string_view const raw) {
  if (raw == "agy") {
    return AgentProvider::ANTIGRAVITY;
  }
  return parse_agent_provider_wire_name(raw);
}

std::vector<AgentProvider> parse_participants_list(std::vector<std::string> const& raw) {
  std::vector<AgentProvider> out;
  for (std::string const& item : raw) {
    if (std::optional<AgentProvider> const parsed = parse_discussion_provider(item);
        parsed.has_value() && std::ranges::find(out, *parsed) == out.end()) {
      out.push_back(*parsed);
    }
  }
  if (out.empty()) {
    return {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX};
  }
  return out;
}

std::optional<DiscussionId> parse_discussion_id(std::string_view const raw) {
  if (!is_valid_discussion_identifier(raw)) {
    return std::nullopt;
  }
  return DiscussionId(std::string(raw));
}

std::optional<TrayNumber> parse_anonymous_discussion_tray_number(std::string_view const tray_key) {
  constexpr std::string_view ANONYMOUS_PREFIX = "anonymous:";
  if (!tray_key.starts_with(ANONYMOUS_PREFIX)) {
    return std::nullopt;
  }
  std::string_view const digits = tray_key.substr(ANONYMOUS_PREFIX.size());
  int value = 0;
  std::from_chars_result const parsed =
      std::from_chars(digits.data(), digits.data() + digits.size(), value);
  if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size()) {
    return std::nullopt;
  }
  return TrayNumber::from_int(value);
}

bool switch_to_discussion_handoff_tray(TrayManager& trays, std::string_view const tray_key) {
  if (tray_key.empty() || tray_key == trays.active_id().key() ||
      tray_key.starts_with("external:")) {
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
  if (std::optional<TrayNumber> const number = parse_anonymous_discussion_tray_number(tray_key);
      number.has_value()) {
    static_cast<void>(trays.switch_to(*number));
    return true;
  }
  constexpr std::string_view WORKTREE_PREFIX = "worktree:";
  if (tray_key.starts_with(WORKTREE_PREFIX)) {
    std::filesystem::path const root(tray_key.substr(WORKTREE_PREFIX.size()));
    std::error_code ec;
    if (std::filesystem::is_directory(root, ec) && !ec) {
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

void send_discussion_handoff_result_event(std::optional<base::FileDescriptor> const view_descriptor,
                                          DiscussionHandoffResultEventInput const& input) {
  if (!view_descriptor.has_value()) {
    return;
  }
  if (std::optional<std::string> const payload = serialize_discussion_handoff_result_event(input);
      payload.has_value()) {
    write_all(*view_descriptor, encode_pane_view_frame(PaneViewUiEvent{.payload = *payload}));
  }
}

void send_discussion_nudge_result_event(std::optional<base::FileDescriptor> const view_descriptor,
                                        DiscussionNudgeResultEventInput const& input) {
  if (!view_descriptor.has_value()) {
    return;
  }
  if (std::optional<std::string> const payload = serialize_discussion_nudge_result_event(input);
      payload.has_value()) {
    write_all(*view_descriptor, encode_pane_view_frame(PaneViewUiEvent{.payload = *payload}));
  }
}

}  // namespace

std::optional<std::filesystem::path> resolve_tray_workspace_directory(
    TrayManager const& trays, std::optional<std::string_view> const tray_key) {
  std::string const effective_key = (tray_key.has_value() && !tray_key->empty())
                                        ? std::string(*tray_key)
                                        : trays.active_id().key();
  if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(effective_key);
      snap.has_value()) {
    if (snap->id.kind() == TrayIdKind::WORKTREE) {
      return snap->id.worktree_root();
    }
    if (std::optional<PaneId> const pane_id = trays.tray_focused_pane_id(effective_key);
        pane_id.has_value()) {
      return trays.pane_working_directory(effective_key, *pane_id);
    }
    return std::nullopt;
  }
  constexpr std::string_view WORKTREE_PREFIX = "worktree:";
  if (effective_key.starts_with(WORKTREE_PREFIX)) {
    std::filesystem::path root(effective_key.substr(WORKTREE_PREFIX.size()));
    std::error_code ec;
    if (std::filesystem::is_directory(root, ec) && !ec) {
      return root;
    }
  }
  return std::nullopt;
}

bool open_discussion_in_ui(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                           AgentContext& agent, WorkspaceServices& services, DiscussionId const& id,
                           ParentChannels const channels) {
  Discussion const* existing = services.discussion.manager.find(id);
  if (existing == nullptr) {
    return false;
  }
  if (existing->state == AgentSessionState::ARCHIVED) {
    if (!services.discussion.manager.reopen_archived(id, current_discussion_timestamp())) {
      return false;
    }
    existing = services.discussion.manager.find(id);
    if (existing == nullptr) {
      return false;
    }
  }
  agent.runtime.cancel_archive_confirmation();
  services.discussion.manager.cancel_archive_confirmation();
  dispatcher.cancel_pending_pane_close();
  services.clipboard.overlay.reset();
  services.ledger.overlay.reset();
  agent.overlay.reset();
  trays.clear_active_worktree_management_overlay();

  services.discussion.manager.set_open_discussion(id);
  send_open_discussion_event(channels.view, id);
  send_discussion_detail_event(channels.view, *existing, services.discussion.queue, agent.runtime);
  return true;
}

bool poll_completed_discussion_turns(TrayManager& trays, ParentCommandDispatcher const& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     ParentChannels const channels, bool const browser_pane_view) {
  std::vector<DiscussionId> const changed =
      services.discussion.manager.poll_completed_turns(current_discussion_timestamp());
  if (changed.empty()) {
    return false;
  }
  services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
  reload_agent_overlay_if_open(agent, services);
  publish_parent_status(trays, dispatcher, agent, services, channels.status);
  std::optional<DiscussionId> const open_id = services.discussion.manager.open_discussion_id();
  for (DiscussionId const& id : changed) {
    if (open_id.has_value() && *open_id == id) {
      if (Discussion const* const detail = services.discussion.manager.find(id);
          detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, services.discussion.queue,
                                     agent.runtime);
      }
    }
  }
  if (agent.overlay != nullptr) {
    redraw_active_surface(trays, agent, services, browser_pane_view);
  }
  return true;
}

bool handle_discussion_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                      AgentContext& agent, WorkspaceServices& services,
                                      std::string_view const payload, base::TerminalSize const size,
                                      ParentChannels const channels) {
  static_cast<void>(size);
  std::optional<BrowserDiscussionActionPayload> const parsed =
      parse_browser_discussion_action(payload);
  if (!parsed.has_value()) {
    return false;
  }
  BrowserDiscussionActionPayload const& action = *parsed;
  DiscussionManager& manager = services.discussion.manager;
  UnifiedQueueCoordinator& queue = services.discussion.queue;
  DiscussionTimestamp const now = current_discussion_timestamp();
  std::string_view const kind = action.action;

  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;

  if (kind == "create") {
    std::string workspace_input = base::trim_ascii_whitespace(action.workspace_path);
    std::string tray_key = base::trim_ascii_whitespace(action.tray_key);
    std::string tray_label;
    bool tray_valid = true;
    if (tray_key.empty()) {
      tray_key = trays.active_id().key();
      tray_label = trays.active_id().label();
    } else if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(tray_key);
               snap.has_value()) {
      tray_label = snap->id.label();
    } else {
      manager.set_status_notice("Unknown destination tray specified for discussion.");
      publish = true;
      tray_valid = false;
    }
    bool workspace_resolved_ok = tray_valid;
    if (workspace_resolved_ok && workspace_input.empty()) {
      std::optional<std::filesystem::path> const resolved_tray_ws =
          resolve_tray_workspace_directory(trays, std::string_view(tray_key));
      if (!resolved_tray_ws.has_value() || resolved_tray_ws->empty()) {
        manager.set_status_notice(
            "Unable to determine live workspace directory for tray; enter an explicit workspace "
            "path.");
        publish = true;
        workspace_resolved_ok = false;
      } else {
        workspace_input = resolved_tray_ws->string();
      }
    }

    std::optional<std::string> ledger_id;
    bool ledger_valid = true;
    if (!action.ledger_item_id.empty()) {
      if (!is_valid_ledger_item_id(action.ledger_item_id)) {
        manager.set_status_notice("Invalid ledger item ID.");
        publish = true;
        ledger_valid = false;
      } else {
        ledger_id = action.ledger_item_id;
      }
    }

    if (workspace_resolved_ok && ledger_valid) {
      DiscussionLocationResolution const loc_res =
          resolve_discussion_location({.tray_key = tray_key,
                                       .tray_label = tray_label,
                                       .workspace_path = workspace_input,
                                       .shutdown_check = is_parent_shutdown_requested});
      if (!loc_res.location.has_value()) {
        manager.set_status_notice(loc_res.error.value_or("Invalid discussion workspace."));
        publish = true;
      } else {
        std::vector<AgentProvider> const participants =
            parse_participants_list(action.participants);
        DiscussionCreateOutcome const created =
            manager.create_and_start(action.topic, *loc_res.location, participants, now, ledger_id);
        if (!created.id.has_value()) {
          manager.set_status_notice(created.error.value_or("Failed to start discussion."));
          publish = true;
        } else {
          if (ledger_id.has_value()) {
            static_cast<void>(services.ledger.manager.record_dispatch(
                LedgerDispatchRecord{
                    .id = LedgerItemId(*ledger_id),
                    .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
                    .provider = "discussion",
                    .tray_key = loc_res.location->tray_key,
                    .session_id = std::nullopt,
                    .discussion_id = created.id->value(),
                },
                current_ledger_timestamp_ms()));
            send_ledger_snapshot_event(channels.view, services.ledger.manager);
          }
          static_cast<void>(
              open_discussion_in_ui(trays, dispatcher, agent, services, *created.id, channels));
          sources_invalidated = true;
          redraw = true;
          publish = true;
        }
      }
    }
  } else if (kind == "open") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      if (open_discussion_in_ui(trays, dispatcher, agent, services, *id, channels)) {
        sources_invalidated = true;
        redraw = true;
        publish = true;
      }
    }
  } else if (kind == "close") {
    std::optional<DiscussionId> const target = parse_discussion_id(action.discussion_id);
    if (!target.has_value() || manager.open_discussion_id() == target) {
      manager.set_open_discussion(std::nullopt);
      publish = true;
    }
  } else if (kind == "refreshDetail") {
    std::optional<DiscussionId> target = parse_discussion_id(action.discussion_id);
    if (!target.has_value()) {
      target = manager.open_discussion_id();
    }
    if (target.has_value()) {
      if (Discussion const* const detail = manager.find(*target); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
      }
    }
  } else if (kind == "loadTranscript") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        constexpr std::size_t WIRE_TRANSCRIPT_PAGE_BYTES = static_cast<std::size_t>(48U) * 1024U;
        DiscussionTranscriptPage const page = slice_discussion_transcript(
            *detail,
            DiscussionTranscriptPageRequest{
                .from_index = action.from_index,
                .from_prose_byte_offset = action.from_prose_byte_offset,
                .max_turns = action.max_turns == 0U ? DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS
                                                    : action.max_turns,
                .max_bytes = WIRE_TRANSCRIPT_PAGE_BYTES,
            });
        send_discussion_transcript_page_event(channels.view, page, action.request_id);
      }
    }
  } else if (kind == "markSeen") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      if (manager.mark_seen(*id, action.summary_revision, now)) {
        reload_agent_overlay_if_open(agent, services);
        if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
          send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
        }
        publish = true;
        redraw = agent.overlay != nullptr;
      }
    }
  } else if (kind == "nudge") {
    auto emit_nudge_error = [&](std::string const& message) {
      manager.set_status_notice(message);
      send_discussion_nudge_result_event(channels.view, DiscussionNudgeResultEventInput{
                                                            .request_id = action.request_id,
                                                            .discussion_id = action.discussion_id,
                                                            .ok = false,
                                                            .error = message,
                                                        });
      publish = true;
    };
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        !id.has_value()) {
      emit_nudge_error("Invalid discussion ID for nudge.");
    } else if (manager.nudge(*id, action.message, action.answered_decision_ids, now)) {
      reload_agent_overlay_if_open(agent, services);
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
      }
      send_discussion_nudge_result_event(channels.view, DiscussionNudgeResultEventInput{
                                                            .request_id = action.request_id,
                                                            .discussion_id = id->value(),
                                                            .ok = true,
                                                        });
      publish = true;
      redraw = agent.overlay != nullptr;
    } else {
      emit_nudge_error(
          manager.status_notice().value_or("Unable to accept nudge for this discussion."));
    }
  } else if (kind == "pause") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.pause(*id)) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
      }
      publish = true;
    }
  } else if (kind == "resume") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.resume(*id, now)) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
      }
      publish = true;
    }
  } else if (kind == "cancel") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.cancel_active_turn(*id, now)) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
      }
      publish = true;
    }
  } else if (kind == "retry") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.retry(*id, now)) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
      }
      publish = true;
    }
  } else if (kind == "archive") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      agent.runtime.cancel_archive_confirmation();
      AgentArchiveOutcome const outcome = manager.request_archive(*id, now);
      if (outcome == AgentArchiveOutcome::ARCHIVED) {
        queue.sync_from_sources(agent.runtime, manager);
        reload_agent_overlay_if_open(agent, services);
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
      publish = outcome != AgentArchiveOutcome::NOT_FOUND;
    }
  } else if (kind == "confirmArchive") {
    std::optional<DiscussionId> const expected_id = parse_discussion_id(action.discussion_id);
    if (!expected_id.has_value() || action.confirmation_generation == 0U) {
      if (manager.pending_archive_confirmation().has_value()) {
        manager.set_status_notice("Archive confirmation requires matching discussion target.");
        publish = true;
      }
    } else if (manager.resolve_archive_confirmation(
                   DiscussionArchiveConfirmationInput{
                       .confirmed = action.confirmed,
                       .expected_id = expected_id,
                       .expected_generation = action.confirmation_generation,
                   },
                   now)) {
      queue.sync_from_sources(agent.runtime, manager);
      reload_agent_overlay_if_open(agent, services);
      redraw = agent.overlay != nullptr;
      sources_invalidated = agent.overlay != nullptr;
      publish = true;
    } else if (manager.pending_archive_confirmation().has_value()) {
      manager.set_status_notice("Archive confirmation ignored: pending discussion changed.");
      publish = true;
    }
  } else if (kind == "reopen") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.reopen_archived(*id, now)) {
      static_cast<void>(open_discussion_in_ui(trays, dispatcher, agent, services, *id, channels));
      sources_invalidated = true;
      redraw = true;
      publish = true;
    }
  } else if (kind == "togglePriority") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = id->value()};
      if (queue.toggle_priority(key, agent.runtime, manager)) {
        reload_agent_overlay_if_open(agent, services, std::nullopt, id->value());
        if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
          send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
        }
        publish = true;
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
    }
  } else if (kind == "movePriority") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = id->value()};
      AgentPriorityDirection const dir =
          action.direction == "down" ? AgentPriorityDirection::DOWN : AgentPriorityDirection::UP;
      if (queue.move_priority(key, dir, agent.runtime, manager)) {
        reload_agent_overlay_if_open(agent, services, std::nullopt, id->value());
        if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
          send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
        }
        publish = true;
        redraw = agent.overlay != nullptr;
        sources_invalidated = agent.overlay != nullptr;
      }
    }
  } else if (kind == "handoff") {
    auto fail_handoff = [&](std::string const& message) {
      manager.set_status_notice(message);
      send_discussion_handoff_result_event(channels.view, DiscussionHandoffResultEventInput{
                                                              .request_id = action.request_id,
                                                              .discussion_id = action.discussion_id,
                                                              .ok = false,
                                                              .error = message,
                                                          });
      publish = true;
    };
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        !id.has_value()) {
      fail_handoff("Invalid discussion ID for handoff.");
    } else {
      Discussion const* const existing = manager.find(*id);
      if (existing == nullptr) {
        fail_handoff("Discussion is not available for handoff.");
      } else if (std::optional<std::string> const ineligible =
                     discussion_handoff_ineligible_reason(*existing);
                 ineligible.has_value()) {
        send_discussion_detail_event(channels.view, *existing, queue, agent.runtime);
        fail_handoff(*ineligible);
      } else if (action.summary_revision == 0U ||
                 action.summary_revision != existing->summary_revision) {
        send_discussion_detail_event(channels.view, *existing, queue, agent.runtime);
        fail_handoff(
            "Discussion summary changed since preview opened; refresh preview before handing off.");
      } else {
        Discussion const snapshot = *existing;
        std::optional<AgentProvider> const chosen = parse_discussion_provider(action.provider);
        bool has_live_implementer = false;
        if (snapshot.bound_implementer_session_id.has_value()) {
          if (AgentSession const* const bound =
                  agent.runtime.find(*snapshot.bound_implementer_session_id);
              bound != nullptr && bound->state != AgentSessionState::ARCHIVED &&
              bound->state != AgentSessionState::CLOSED) {
            has_live_implementer = true;
          }
        }
        std::error_code dir_error;
        bool const workspace_ready =
            !snapshot.location.workspace_path.empty() &&
            std::filesystem::is_directory(snapshot.location.workspace_path, dir_error) &&
            !dir_error;

        if (!chosen.has_value() ||
            std::ranges::find(snapshot.participants, *chosen) == snapshot.participants.end()) {
          fail_handoff("Select one of the discussion participants as implementer.");
        } else if (base::trim_ascii_whitespace(action.prompt).empty()) {
          fail_handoff("Handoff prompt must not be empty.");
        } else if (has_live_implementer && !action.allow_replace_live_implementer) {
          send_discussion_detail_event(channels.view, snapshot, queue, agent.runtime);
          fail_handoff("Discussion already has a live implementer (" +
                       snapshot.bound_implementer_session_id->value() +
                       "); confirm replacement before launching a new one.");
        } else if (!workspace_ready) {
          fail_handoff("Handoff blocked: frozen workspace directory no longer exists.");
        } else if (!switch_to_discussion_handoff_tray(trays, snapshot.location.tray_key)) {
          fail_handoff("Handoff blocked: target tray '" + snapshot.location.tray_key +
                       "' is unavailable.");
        } else {
          try {
            std::string const& approved_prompt = action.prompt;
            std::string const launch_tray_key = trays.active_id().key();

            AgentLaunchProvenance provenance{
                .spawned_by = "Discussion " + snapshot.id.value(),
                .ledger_item_id = snapshot.ledger_item_id,
                .spawn_depth = 0U,
            };
            AgentLaunchResult const launched = launch_agent_in_tray(
                trays, dispatcher, agent, services, launch_tray_key, *chosen, approved_prompt,
                channels, std::move(provenance), snapshot.location.workspace_path);
            sources_invalidated = launched.sources_invalidated || sources_invalidated;
            redraw = launched.redraw || redraw;

            if (!launched.launched || !launched.session_id.has_value()) {
              fail_handoff(
                  launched.error.value_or("Failed to launch implementer agent for handoff."));
            } else {
              // Implementer is now running: separate discussion & ledger persistence errors so
              // they never report a false launch failure after the provider actually started.
              bool disc_persisted = false;
              std::string warning_detail;
              try {
                disc_persisted = manager.record_handoff(snapshot.id, *chosen, approved_prompt,
                                                        *launched.session_id, now);
                if (!disc_persisted) {
                  warning_detail = manager.status_notice().value_or("discussion store save failed");
                }
              } catch (std::exception const& error) {
                warning_detail = std::string("discussion store error: ") + error.what();
              }

              bool ledger_persisted = true;
              if (snapshot.ledger_item_id.has_value() &&
                  is_valid_ledger_item_id(*snapshot.ledger_item_id)) {
                try {
                  LedgerMutationResult const dispatch_res = services.ledger.manager.record_dispatch(
                      LedgerDispatchRecord{
                          .id = LedgerItemId(*snapshot.ledger_item_id),
                          .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
                          .provider = std::string(agent_provider_wire_name(*chosen)),
                          .tray_key = launched.tray_key,
                          .session_id = launched.session_id->value(),
                          .discussion_id = snapshot.id.value(),
                      },
                      current_ledger_timestamp_ms());
                  if (!dispatch_res.ok) {
                    ledger_persisted = false;
                    if (!warning_detail.empty()) {
                      warning_detail += "; ";
                    }
                    warning_detail += "ledger save failed: " +
                                      dispatch_res.error.value_or("record_dispatch returned false");
                  } else {
                    send_ledger_snapshot_event(channels.view, services.ledger.manager);
                  }
                } catch (std::exception const& error) {
                  ledger_persisted = false;
                  if (!warning_detail.empty()) {
                    warning_detail += "; ";
                  }
                  warning_detail += std::string("ledger save failed: ") + error.what();
                }
              }

              if (launched.pane_id.has_value()) {
                static_cast<void>(trays.focus_tray_pane(launched.tray_key, *launched.pane_id));
              }
              if (Discussion const* const updated = manager.find(snapshot.id); updated != nullptr) {
                send_discussion_detail_event(channels.view, *updated, queue, agent.runtime);
              }
              send_discussion_handoff_result_event(channels.view,
                                                   DiscussionHandoffResultEventInput{
                                                       .request_id = action.request_id,
                                                       .discussion_id = snapshot.id.value(),
                                                       .ok = true,
                                                       .session_id = launched.session_id->value(),
                                                   });
              manager.set_open_discussion(std::nullopt);
              if (disc_persisted && ledger_persisted) {
                manager.set_status_notice("Handed off to " +
                                          std::string(agent_provider_display_name(*chosen)) + " (" +
                                          launched.session_id->value() + ")");
              } else {
                manager.set_status_notice(
                    "Implementer launched (" + launched.session_id->value() +
                    "), but metadata save reported a warning: " + warning_detail);
              }
              sources_invalidated = true;
              redraw = true;
              publish = true;
            }
          } catch (std::exception const& error) {
            fail_handoff(std::string("Handoff failed unexpectedly: ") + error.what());
          }
        }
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

TrayAgentSpawnResult start_ledger_discussion(TrayManager& trays,
                                             ParentCommandDispatcher& dispatcher,
                                             AgentContext& agent, WorkspaceServices& services,
                                             TrayAgentSpawnRequest const& request,
                                             std::string_view const tray_key,
                                             std::filesystem::path const& workspace_path,
                                             ParentChannels const channels) {
  std::string topic = base::trim_ascii_whitespace(request.initial_prompt);
  if (topic.empty() && request.ledger_item_id.has_value() &&
      is_valid_ledger_item_id(*request.ledger_item_id)) {
    static_cast<void>(services.ledger.manager.reload_if_changed());
    if (LedgerItem const* const item =
            services.ledger.manager.find(LedgerItemId(*request.ledger_item_id));
        item != nullptr) {
      topic = item->title;
      if (!item->details.empty()) {
        topic += "\n\n" + item->details;
      }
    }
  }
  if (topic.empty()) {
    topic = "Multi-provider design discussion";
  }

  std::string tray_label;
  if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(tray_key); snap.has_value()) {
    tray_label = snap->id.label();
  }
  std::string const workspace_str = workspace_path.string();
  DiscussionLocationResolution const loc_res =
      resolve_discussion_location({.tray_key = tray_key,
                                   .tray_label = tray_label,
                                   .workspace_path = workspace_str,
                                   .shutdown_check = is_parent_shutdown_requested});
  if (!loc_res.location.has_value()) {
    TrayAgentSpawnResult err;
    err.ok = false;
    err.error = loc_res.error.value_or("Invalid discussion workspace.");
    return err;
  }

  std::optional<std::string> valid_ledger_id;
  if (request.ledger_item_id.has_value() && !request.ledger_item_id->empty()) {
    if (!is_valid_ledger_item_id(*request.ledger_item_id)) {
      TrayAgentSpawnResult err;
      err.ok = false;
      err.error = "Invalid ledger item ID.";
      return err;
    }
    valid_ledger_id = request.ledger_item_id;
  }

  DiscussionCreateOutcome const created = services.discussion.manager.create_and_start(
      std::move(topic), *loc_res.location, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
      current_discussion_timestamp(), valid_ledger_id);
  if (!created.id.has_value()) {
    TrayAgentSpawnResult err;
    err.ok = false;
    err.error = created.error.value_or("Failed to start discussion.");
    return err;
  }

  if (valid_ledger_id.has_value()) {
    static_cast<void>(services.ledger.manager.record_dispatch(
        LedgerDispatchRecord{
            .id = LedgerItemId(*valid_ledger_id),
            .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
            .provider = "discussion",
            .tray_key = loc_res.location->tray_key,
            .session_id = std::nullopt,
            .discussion_id = created.id->value(),
        },
        current_ledger_timestamp_ms()));
    send_ledger_snapshot_event(channels.view, services.ledger.manager);
  }

  if (request.focus) {
    static_cast<void>(
        open_discussion_in_ui(trays, dispatcher, agent, services, *created.id, channels));
  }

  return TrayAgentSpawnResult{
      .ok = true,
      .status = "started",
      .tray_key = loc_res.location->tray_key,
      .branch = request.branch,
      .worktree_path = loc_res.location->workspace_path.string(),
      .session_id = {},
      .discussion_id = created.id->value(),
      .ledger_item_id = request.ledger_item_id.value_or(std::string{}),
      .error = {},
      .sources_invalidated = true,
      .redraw = request.focus,
  };
}

}  // namespace moe::parent
