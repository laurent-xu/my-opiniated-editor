#include <algorithm>
#include <charconv>
#include <chrono>
#include <csignal>
#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_id.h"
#include "src/parent/discussion/discussion_manager.h"
#include "src/parent/discussion/discussion_queue_projection.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_review_reducer.h"
#include "src/parent/discussion/discussion_snapshot.h"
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

std::optional<DiscussionMode> parse_discussion_mode(std::string_view const raw) {
  if (raw.empty() || raw == "synthesis") {
    return DiscussionMode::SYNTHESIS;
  }
  if (raw == "iterative") {
    return DiscussionMode::ITERATIVE;
  }
  return std::nullopt;
}

struct ParsedParticipantsResult {
  std::vector<AgentProvider> participants;
  std::optional<std::string> error = std::nullopt;
};

ParsedParticipantsResult parse_participants_list(std::vector<std::string> const& raw) {
  if (raw.empty()) {
    return {.participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX}};
  }
  std::vector<AgentProvider> out;
  out.reserve(raw.size());
  for (std::string const& item : raw) {
    std::optional<AgentProvider> const parsed = parse_discussion_provider(item);
    if (!parsed.has_value()) {
      return {.participants = {},
              .error = "Unknown discussion participant provider: '" + item + "'."};
    }
    if (std::ranges::find(out, *parsed) != out.end()) {
      return {.participants = {},
              .error = "Duplicate discussion participant provider: '" + item + "'."};
    }
    out.push_back(*parsed);
  }
  return {.participants = std::move(out)};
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

struct DiscussionFinalizeCreateResult {
  std::optional<DiscussionId> id = std::nullopt;
  std::optional<std::string> error = std::nullopt;
  bool redraw = false;
  bool sources_invalidated = false;
};

struct DiscussionCreateSpec {
  DiscussionLocation location;
  std::string topic;
  DiscussionMode mode = DiscussionMode::SYNTHESIS;
  std::optional<AgentProvider> manager_provider = std::nullopt;
  std::vector<AgentProvider> participants;
  std::optional<std::string> ledger_item_id = std::nullopt;
  bool autopilot_enabled = false;
  std::optional<AgentProvider> autopilot_implementer_provider = std::nullopt;
  bool open_in_ui = true;
};

struct ReviewFindingsDeliveryAttempt {
  bool delivered = false;
  bool changed = false;
  std::optional<std::string> error = std::nullopt;
  std::optional<AgentProvider> bound_provider = std::nullopt;
  std::optional<AgentSessionId> bound_session_id = std::nullopt;
};

ReviewFindingsDeliveryAttempt deliver_review_findings_to_live_implementer(
    TrayManager& trays, AgentContext& agent, WorkspaceServices& services, DiscussionId const& id,
    CheckpointId const& checkpoint_id, std::uint32_t const pass_number,
    bool const require_idle_implementer, DiscussionTimestamp const now,
    ParentChannels const channels) {
  DiscussionManager& manager = services.discussion.manager;
  Discussion const* const existing = manager.find(id);
  CodingReviewCheckpoint const* const checkpoint =
      existing != nullptr ? latest_review_checkpoint(*existing) : nullptr;
  if (existing == nullptr || checkpoint == nullptr || checkpoint->id != checkpoint_id ||
      checkpoint->pass_number != pass_number ||
      checkpoint->status != ReviewCheckpointStatus::FINDINGS_READY) {
    return {.error = "Review findings are not ready to send for this checkpoint."};
  }
  AgentSession const* const bound = agent.runtime.find(checkpoint->implementer_session_id);
  bool const live_pane = bound != nullptr && bound->state != AgentSessionState::ARCHIVED &&
                         bound->state != AgentSessionState::CLOSED &&
                         pane_owned_by_live_agent_session(agent, trays, bound->location.tray_key,
                                                          bound->location.pane_id, bound->id);
  if (!live_pane) {
    return {.error = "Bound implementer session (" + checkpoint->implementer_session_id.value() +
                     ") is no longer live on its pane -- inspect pane or hand off a new "
                     "implementer."};
  }
  if (require_idle_implementer && bound->state != AgentSessionState::UNREAD_FINISHED &&
      bound->state != AgentSessionState::SEEN_IDLE) {
    return {};
  }

  DiscussionSnapshotCaptureResult const fresh_snap =
      capture_discussion_snapshot(DiscussionSnapshotRequest{
          .workspace_path = existing->location.workspace_path,
          .explicit_base_commit = existing->explicit_diff_base,
          .implementer_start_commit = existing->implementer_start_commit,
      });
  if (!fresh_snap.snapshot.has_value()) {
    return {.error =
                fresh_snap.error.value_or("Failed to verify workspace snapshot before delivery.")};
  }

  AgentSessionId const bound_id = bound->id;
  AgentProvider const bound_provider = bound->provider;
  std::string const bound_tray_key = bound->location.tray_key;
  PaneId const bound_pane_id = bound->location.pane_id;
  SnapshotFingerprint const expected_fp = fresh_snap.snapshot->fingerprint;

  CodingReviewDeliveryResult const delivered =
      manager.deliver_review_findings(id, checkpoint_id, pass_number, expected_fp, now);
  if (!delivered.ok) {
    return {.delivered = false,
            .changed = delivered.stale,
            .error = delivered.error.empty() ? "Review findings could not be delivered."
                                             : delivered.error};
  }

  Discussion const* const updated = manager.find(id);
  CodingReviewCheckpoint const* const updated_chk =
      updated != nullptr ? latest_review_checkpoint(*updated) : nullptr;
  if (updated == nullptr || updated_chk == nullptr) {
    return {.delivered = false, .changed = true, .error = "Review checkpoint became unavailable."};
  }

  std::string const payload_text = format_review_delivery_payload(*updated, *updated_chk);
  bool const enqueued = enqueue_pane_paste(trays, agent, services.clipboard,
                                           PanePasteRequest{
                                               .tray_key = bound_tray_key,
                                               .pane_id = bound_pane_id,
                                               .text = payload_text,
                                               .submit_enter_after = true,
                                               .expected_agent_session_id = bound_id,
                                               .review_delivery_guard =
                                                   PendingReviewDeliveryGuard{
                                                       .discussion_id = id,
                                                       .checkpoint_id = checkpoint_id,
                                                       .pass_number = pass_number,
                                                       .expected_fingerprint = expected_fp,
                                                   },
                                           },
                                           &services.discussion, channels.view);
  if (!enqueued) {
    static_cast<void>(
        manager.mark_review_stale(id, checkpoint_id, pass_number,
                                  "Unable to write review findings to implementer pane.", now));
    return {.delivered = false,
            .changed = true,
            .error = "Unable to write review findings to implementer pane."};
  }
  return {
      .delivered = true,
      .changed = true,
      .error = std::nullopt,
      .bound_provider = bound_provider,
      .bound_session_id = bound_id,
  };
}

DiscussionFinalizeCreateResult finalize_discussion_create(
    TrayManager& trays, ParentCommandDispatcher& dispatcher, AgentContext& agent,
    WorkspaceServices& services, DiscussionCreateSpec spec, ParentChannels const channels) {
  DiscussionManager& manager = services.discussion.manager;
  DiscussionCreateOutcome const created = manager.create_and_start(
      std::move(spec.topic), spec.location, std::move(spec.participants),
      current_discussion_timestamp(), spec.ledger_item_id, spec.mode, spec.manager_provider,
      spec.autopilot_enabled, spec.autopilot_implementer_provider);
  if (!created.id.has_value()) {
    std::string const err = created.error.value_or("Failed to start discussion.");
    manager.set_status_notice(err);
    return {.error = err};
  }
  std::optional<std::string> ledger_warning;
  if (spec.ledger_item_id.has_value() && is_valid_ledger_item_id(*spec.ledger_item_id)) {
    LedgerMutationResult const dispatch_res = services.ledger.manager.record_dispatch(
        LedgerDispatchRecord{
            .id = LedgerItemId(*spec.ledger_item_id),
            .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
            .provider = "discussion",
            .tray_key = spec.location.tray_key,
            .session_id = std::nullopt,
            .discussion_id = created.id->value(),
        },
        current_ledger_timestamp_ms());
    if (!dispatch_res.ok) {
      ledger_warning = "Discussion started, but ledger link save failed: " +
                       dispatch_res.error.value_or("record_dispatch returned false");
    } else {
      send_ledger_snapshot_event(channels.view, services.ledger.manager);
    }
  }
  services.discussion.queue.sync_from_sources(agent.runtime, manager);
  reload_agent_overlay_if_open(agent, services);
  bool opened = false;
  if (spec.open_in_ui) {
    opened = open_discussion_in_ui(trays, dispatcher, agent, services, *created.id, channels);
  }
  if (ledger_warning.has_value()) {
    manager.set_status_notice(*ledger_warning);
  }
  return {
      .id = created.id,
      .error = std::nullopt,
      .redraw = opened || agent.overlay != nullptr,
      .sources_invalidated = true,
  };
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
                           ParentChannels const channels,
                           std::optional<QuotedPromptContext> const& quoted) {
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
  ++services.user_navigation_epoch;
  send_open_discussion_event(channels.view, id, quoted);
  send_discussion_detail_event(channels.view, *existing, services.discussion.queue, agent.runtime,
                               services.discussion.manager.live_progress(id));
  return true;
}

bool maybe_run_autopilot_step(TrayManager& trays, ParentCommandDispatcher const& dispatcher,
                              AgentContext& agent, WorkspaceServices& services,
                              DiscussionId const& id, ParentChannels const channels,
                              bool const browser_pane_view) {
  DiscussionManager& manager = services.discussion.manager;
  DiscussionTimestamp const now = current_discussion_timestamp();
  Discussion const* const existing = manager.find(id);
  if (existing == nullptr || !existing->autopilot_enabled || existing->paused ||
      existing->state == AgentSessionState::ARCHIVED ||
      existing->state == AgentSessionState::WORKING) {
    return false;
  }

  // Path A: Uncontested settled brief -> automatically launch implementer without stealing focus.
  if (discussion_eligible_for_autopilot_handoff(*existing) &&
      !has_pending_handoff_for_discussion(agent, id)) {
    Discussion const snapshot = *existing;
    std::optional<AgentProvider> const chosen = resolve_autopilot_implementer_provider(snapshot);
    std::error_code dir_error;
    bool const workspace_ready =
        !snapshot.location.workspace_path.empty() &&
        std::filesystem::is_directory(snapshot.location.workspace_path, dir_error) && !dir_error;
    std::string const approved_prompt = build_discussion_handoff_prompt(snapshot);
    if (!chosen.has_value() || !workspace_ready ||
        base::trim_ascii_whitespace(approved_prompt).empty() ||
        approved_prompt.find('\0') != std::string::npos ||
        approved_prompt.size() > MAX_EXECVE_AGENT_PROMPT_BYTES) {
      static_cast<void>(
          manager.mark_autopilot_handoff_attempted(snapshot.id, snapshot.summary_revision, now));
      if (!workspace_ready) {
        manager.set_status_notice("Autopilot paused: frozen workspace directory no longer exists.");
      } else if (approved_prompt.size() > MAX_EXECVE_AGENT_PROMPT_BYTES) {
        manager.set_status_notice(
            "Autopilot paused: handoff prompt exceeds 120 KiB direct-delivery limit.");
      }
      return true;
    }

    std::string launch_tray_key;
    if (!snapshot.location.tray_key.empty() &&
        trays.tray_snapshot(snapshot.location.tray_key).has_value()) {
      launch_tray_key = snapshot.location.tray_key;
    } else if (snapshot.location.tray_key.empty() ||
               snapshot.location.tray_key.starts_with("external:") ||
               switch_to_discussion_handoff_tray(trays, snapshot.location.tray_key)) {
      launch_tray_key = trays.active_id().key();
    } else {
      static_cast<void>(
          manager.mark_autopilot_handoff_attempted(snapshot.id, snapshot.summary_revision, now));
      manager.set_status_notice("Autopilot paused: target tray '" + snapshot.location.tray_key +
                                "' is unavailable.");
      return true;
    }

    static_cast<void>(
        manager.mark_autopilot_handoff_attempted(snapshot.id, snapshot.summary_revision, now));
    try {
      AgentLaunchProvenance provenance{
          .spawned_by = "Discussion " + snapshot.id.value() + " (Autopilot)",
          .ledger_item_id = snapshot.ledger_item_id,
          .spawn_depth = 0U,
      };
      PendingDiscussionHandoffInfo handoff_info{
          .discussion_id = snapshot.id,
          .request_id = {},
          .provider = *chosen,
          .approved_prompt = approved_prompt,
          .approved_summary_revision = snapshot.summary_revision,
          .allow_replace_live_implementer = false,
          .autopilot_initiated = true,
          .ledger_item_id = snapshot.ledger_item_id,
          .initiating_navigation_epoch = services.user_navigation_epoch,
      };
      AgentLaunchResult const launched = launch_agent_in_tray(
          trays, dispatcher, agent, services, launch_tray_key, *chosen, approved_prompt, channels,
          std::move(provenance), snapshot.location.workspace_path, handoff_info,
          /*ledger_dispatch_mode=*/std::nullopt, /*success_notice=*/std::nullopt,
          /*focus_on_complete=*/false);
      if (launched.pending) {
        manager.set_status_notice("Autopilot starting " +
                                  std::string(agent_provider_display_name(*chosen)) + "...");
      } else if (!launched.launched || !launched.session_id.has_value()) {
        manager.set_status_notice("Autopilot handoff failed: " +
                                  launched.error.value_or("unable to launch implementer agent."));
      } else {
        finalize_discussion_handoff_launch(trays, dispatcher, agent, services, handoff_info,
                                           launched.tray_key, launched.pane_id,
                                           *launched.session_id, channels, browser_pane_view);
      }
    } catch (std::exception const& error) {
      manager.set_status_notice(std::string("Autopilot handoff failed: ") + error.what());
    }
    return true;
  }

  // Path B: Actionable review findings -> automatically deliver to idle bound implementer.
  CodingReviewCheckpoint const* const checkpoint = latest_review_checkpoint(*existing);
  if (checkpoint != nullptr && checkpoint->status == ReviewCheckpointStatus::FINDINGS_READY &&
      existing->batched_user_decisions.empty() && !has_controversial_review_finding(*checkpoint)) {
    if (checkpoint->pass_number >= MAX_AUTOPILOT_REVIEW_PASSES ||
        checkpoint->burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
      manager.set_status_notice("Autopilot review cap reached (" +
                                std::to_string(MAX_AUTOPILOT_REVIEW_PASSES) +
                                " passes) -- review findings manually or click Send findings.");
      return true;
    }
    CheckpointId const target_checkpoint = checkpoint->id;
    std::uint32_t const target_pass = checkpoint->pass_number;
    ReviewFindingsDeliveryAttempt const attempt = deliver_review_findings_to_live_implementer(
        trays, agent, services, id, target_checkpoint, target_pass,
        /*require_idle_implementer=*/true, now, channels);
    if (attempt.delivered) {
      std::string const provider_name =
          attempt.bound_provider.has_value()
              ? std::string(agent_provider_display_name(*attempt.bound_provider))
              : std::string("implementer");
      std::string const sess_suffix = attempt.bound_session_id.has_value()
                                          ? " (" + attempt.bound_session_id->value() + ")"
                                          : std::string{};
      manager.set_status_notice("Autopilot sent pass " + std::to_string(target_pass) +
                                " findings to " + provider_name + sess_suffix + ".");
    } else if (attempt.changed && attempt.error.has_value()) {
      manager.set_status_notice(*attempt.error);
    }
    if (attempt.changed) {
      services.discussion.queue.sync_from_sources(agent.runtime, manager);
      reload_agent_overlay_if_open(agent, services);
      if (manager.open_discussion_id() == id) {
        if (Discussion const* const detail = manager.find(id); detail != nullptr) {
          send_discussion_detail_event(channels.view, *detail, services.discussion.queue,
                                       agent.runtime, manager.live_progress(id));
        }
      }
      return true;
    }
  }
  return false;
}

bool poll_completed_discussion_turns(TrayManager& trays, ParentCommandDispatcher const& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     ParentChannels const channels, bool const browser_pane_view) {
  DiscussionTimestamp const now = current_discussion_timestamp();
  std::vector<DiscussionId> const changed = services.discussion.manager.poll_completed_turns(now);
  std::vector<DiscussionId> const progress_changed =
      services.discussion.manager.poll_live_progress(now);
  if (changed.empty() && progress_changed.empty()) {
    return false;
  }
  std::optional<DiscussionId> const open_id = services.discussion.manager.open_discussion_id();
  if (!changed.empty()) {
    for (DiscussionId const& id : changed) {
      invalidate_pending_handoffs_for_discussion(
          trays, dispatcher, agent, services, id,
          "Discussion updated while implementer was preparing; refresh preview before handing off.",
          channels);
    }
    for (DiscussionId const& id : changed) {
      static_cast<void>(maybe_run_autopilot_step(trays, dispatcher, agent, services, id, channels,
                                                 browser_pane_view));
    }
    services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
    reload_agent_overlay_if_open(agent, services);
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
    for (DiscussionId const& id : changed) {
      if (open_id.has_value() && *open_id == id) {
        if (Discussion const* const detail = services.discussion.manager.find(id);
            detail != nullptr) {
          send_discussion_detail_event(channels.view, *detail, services.discussion.queue,
                                       agent.runtime,
                                       services.discussion.manager.live_progress(id));
        }
      }
    }
    if (agent.overlay != nullptr) {
      redraw_active_surface(trays, agent, services, browser_pane_view);
    }
  }
  for (DiscussionId const& id : progress_changed) {
    if (std::ranges::find(changed, id) != changed.end()) {
      continue;
    }
    if (open_id.has_value() && *open_id == id) {
      if (Discussion const* const detail = services.discussion.manager.find(id);
          detail != nullptr) {
        if (std::optional<DiscussionLiveProgress> const progress =
                services.discussion.manager.live_progress(id);
            progress.has_value()) {
          send_discussion_progress_event(channels.view, *detail, *progress);
        }
      }
    }
  }
  return true;
}

bool poll_pending_discussion_creates(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     ParentChannels const channels, bool const browser_pane_view) {
  if (services.discussion.pending_creates.empty()) {
    return false;
  }
  auto const now = std::chrono::steady_clock::now();
  bool const shutting_down = is_parent_shutdown_requested();
  bool any_completed = false;
  bool any_redraw = false;

  std::size_t index = 0U;
  while (index < services.discussion.pending_creates.size()) {
    std::optional<bool> const git_result =
        services.discussion.pending_creates[index].probe.poll_step(now, shutting_down);
    if (!git_result.has_value()) {
      ++index;
      continue;
    }
    PendingDiscussionCreate finished = std::move(services.discussion.pending_creates[index]);
    services.discussion.pending_creates.erase(services.discussion.pending_creates.begin() +
                                              static_cast<std::ptrdiff_t>(index));
    if (shutting_down || finished.cancelled) {
      continue;
    }
    // R5-H6: Revalidate non-external tray lifetime before finalizing so tray clearing/removal
    // during an async Git probe never resurrects a discussion for a destroyed tray.
    if (!finished.base_location.tray_key.starts_with("external:")) {
      std::optional<TraySnapshot> const tray_snap =
          trays.tray_snapshot(finished.base_location.tray_key);
      if (!tray_snap.has_value()) {
        any_completed = true;
        continue;
      }
    }
    finished.base_location.is_git_repository = *git_result;
    // R6-M2: Require open discussion, active tray, AND active pane to match request time before
    // auto-opening the panel so unrelated terminal navigation never gets hijacked.
    bool const should_open =
        finished.open_in_ui &&
        services.discussion.manager.open_discussion_id() == finished.open_discussion_at_request &&
        trays.active_id().key() == finished.active_tray_at_request &&
        trays.active_focused_pane_id() == finished.active_pane_at_request;
    DiscussionFinalizeCreateResult const created = finalize_discussion_create(
        trays, dispatcher, agent, services,
        DiscussionCreateSpec{
            .location = finished.base_location,
            .topic = std::move(finished.topic),
            .mode = finished.mode,
            .manager_provider = finished.manager_provider,
            .participants = std::move(finished.participants),
            .ledger_item_id = std::move(finished.ledger_item_id),
            .autopilot_enabled = finished.autopilot_enabled,
            .autopilot_implementer_provider = finished.autopilot_implementer_provider,
            .open_in_ui = should_open,
        },
        channels);
    any_redraw = created.redraw || any_redraw;
    any_completed = true;
  }

  if (any_completed && !shutting_down) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
    if (any_redraw) {
      redraw_active_surface(trays, agent, services, browser_pane_view);
    }
  }
  return any_completed;
}

void cancel_pending_discussion_creates(WorkspaceServices& services) {
  std::vector<AsyncGitWorktreeProbe*> probes;
  probes.reserve(services.discussion.pending_creates.size());
  for (PendingDiscussionCreate& pending : services.discussion.pending_creates) {
    pending.cancelled = true;
    probes.push_back(&pending.probe);
  }
  AsyncGitWorktreeProbe::force_kill_and_reap_all_on_shutdown(probes);
  services.discussion.pending_creates.clear();
}

void cancel_pending_discussion_creates_for_tray(WorkspaceServices& services,
                                                std::string_view const tray_key) {
  if (tray_key.empty()) {
    return;
  }
  // R6-M1: Mark cancelled and initiate nonblocking termination; retain the probe entry until
  // poll_pending_discussion_creates observes definitive child reap so tray removal never blocks!
  for (PendingDiscussionCreate& pending : services.discussion.pending_creates) {
    if (pending.base_location.tray_key == tray_key) {
      pending.cancelled = true;
      pending.probe.cancel();
    }
  }
}

void fail_discussion_handoff_launch(TrayManager const& trays,
                                    ParentCommandDispatcher const& dispatcher,
                                    AgentContext const& agent, WorkspaceServices& services,
                                    PendingDiscussionHandoffInfo const& handoff,
                                    std::string const& error_message,
                                    ParentChannels const channels) {
  services.discussion.manager.set_status_notice(error_message);
  services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
  if (!handoff.autopilot_initiated || !handoff.request_id.empty()) {
    send_discussion_handoff_result_event(channels.view,
                                         DiscussionHandoffResultEventInput{
                                             .request_id = handoff.request_id,
                                             .discussion_id = handoff.discussion_id.value(),
                                             .ok = false,
                                             .error = error_message,
                                         });
  }
  publish_parent_status(trays, dispatcher, agent, services, channels.status);
}

void finalize_discussion_handoff_launch(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices& services, PendingDiscussionHandoffInfo const& handoff,
    std::string_view const launched_tray_key, std::optional<PaneId> const launched_pane_id,
    AgentSessionId const& session_id, ParentChannels const channels, bool const browser_pane_view,
    std::optional<std::string> const& extra_warning,
    std::optional<CommittedLaunchIdentity> const committed_launch) {
  DiscussionManager& manager = services.discussion.manager;
  UnifiedQueueCoordinator& queue = services.discussion.queue;

  // R5-H5 + R6-H8: Revalidate discussion eligibility and approved summary revision before binding,
  // so a discussion mutated or archived while the implementer launched can NEVER bind an obsolete
  // approved prompt onto a newer revision! Only terminate the pane foreground process group if it
  // still matches the original launch's committed_pgid, and force-discard the provisional session
  // even if a provider hook already identified it.
  std::optional<std::string> stale_reason = handoff.invalidated_reason;
  if (!stale_reason.has_value()) {
    Discussion const* const current = manager.find(handoff.discussion_id);
    if (current == nullptr || current->state == AgentSessionState::ARCHIVED) {
      stale_reason = "Discussion was archived before handoff completed.";
    } else if (handoff.approved_summary_revision > 0U &&
               current->summary_revision != handoff.approved_summary_revision) {
      stale_reason =
          "Discussion summary changed before handoff completed; refresh preview before handing "
          "off.";
    }
  }
  // R13-H3: Verify the provisional implementer registration survived provider routing and is still
  // active on the exact target tray/pane before recording the handoff binding!
  if (!stale_reason.has_value()) {
    AgentSession const* const bound_session = agent.runtime.find(session_id);
    if (bound_session == nullptr || bound_session->state == AgentSessionState::ARCHIVED ||
        bound_session->state == AgentSessionState::CLOSED ||
        bound_session->location.tray_key != launched_tray_key ||
        (launched_pane_id.has_value() && bound_session->location.pane_id != *launched_pane_id)) {
      stale_reason =
          "Provisional implementer registration was invalidated before handoff completed; "
          "handoff aborted.";
    }
  }
  if (stale_reason.has_value()) {
    agent.revoked_handoff_launch_ids.insert(session_id.value());
    agent.confirmed_verified_launches.erase(session_id.value());
    if (launched_pane_id.has_value()) {
      if (auto const pane_it = agent.confirmed_verified_launches_by_pane.find(
              {std::string(launched_tray_key), *launched_pane_id});
          pane_it != agent.confirmed_verified_launches_by_pane.end() &&
          pane_it->second.session_id == session_id.value()) {
        agent.confirmed_verified_launches_by_pane.erase(pane_it);
      }
    }
    if (launched_pane_id.has_value() && committed_launch.has_value()) {
      static_cast<void>(terminate_committed_verified_launch(trays, agent, launched_tray_key,
                                                            *launched_pane_id, *committed_launch,
                                                            std::chrono::milliseconds(1500)));
    }
    try {
      agent.runtime.rollback_launch(session_id, /*allow_identified=*/true);
    } catch (std::exception const& rollback_err) {
      std::cerr << "workspace_parent: rollback stale handoff launch failed: " << rollback_err.what()
                << '\n';
    }
    reload_agent_overlay_if_open(agent, services);
    fail_discussion_handoff_launch(trays, dispatcher, agent, services, handoff, *stale_reason,
                                   channels);
    return;
  }

  bool disc_persisted = false;
  std::string warning_detail;
  if (extra_warning.has_value() && !extra_warning->empty()) {
    warning_detail = *extra_warning;
  }
  std::optional<std::string> implementer_start_commit;
  if (Discussion const* const current = manager.find(handoff.discussion_id);
      current != nullptr && current->location.is_git_repository) {
    implementer_start_commit = capture_git_head_commit(current->location.workspace_path);
  }
  try {
    disc_persisted = manager.record_handoff(
        handoff.discussion_id, handoff.provider, handoff.approved_prompt, session_id,
        current_discussion_timestamp(), handoff.approved_summary_revision,
        std::move(implementer_start_commit));
    if (!disc_persisted) {
      if (!warning_detail.empty()) {
        warning_detail += "; ";
      }
      warning_detail += manager.status_notice().value_or("discussion store save failed");
    }
  } catch (std::exception const& error) {
    if (!warning_detail.empty()) {
      warning_detail += "; ";
    }
    warning_detail += std::string("discussion store error: ") + error.what();
  }

  bool ledger_persisted = true;
  if (handoff.ledger_item_id.has_value() && is_valid_ledger_item_id(*handoff.ledger_item_id)) {
    try {
      LedgerMutationResult const dispatch_res = services.ledger.manager.record_dispatch(
          LedgerDispatchRecord{
              .id = LedgerItemId(*handoff.ledger_item_id),
              .mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
              .provider = std::string(agent_provider_wire_name(handoff.provider)),
              .tray_key = std::string(launched_tray_key),
              .session_id = session_id.value(),
              .discussion_id = handoff.discussion_id.value(),
          },
          current_ledger_timestamp_ms());
      if (!dispatch_res.ok) {
        ledger_persisted = false;
        if (!warning_detail.empty()) {
          warning_detail += "; ";
        }
        warning_detail +=
            "ledger save failed: " + dispatch_res.error.value_or("record_dispatch returned false");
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

  // R6-H5 + R7-H5: Only steal focus to the launched pane when handoff was manual, no intervening
  // user navigation occurred since handoff started, AND the initiating discussion is STILL open.
  bool const initiating_discussion_still_open =
      !handoff.autopilot_initiated &&
      services.user_navigation_epoch == handoff.initiating_navigation_epoch &&
      manager.open_discussion_id() == handoff.discussion_id;
  if (launched_pane_id.has_value() && initiating_discussion_still_open) {
    static_cast<void>(trays.focus_tray_pane(launched_tray_key, *launched_pane_id));
  }
  if (!handoff.autopilot_initiated || manager.open_discussion_id() == handoff.discussion_id) {
    if (Discussion const* const updated = manager.find(handoff.discussion_id); updated != nullptr) {
      send_discussion_detail_event(channels.view, *updated, queue, agent.runtime);
    }
  }
  if (!handoff.autopilot_initiated || !handoff.request_id.empty()) {
    send_discussion_handoff_result_event(channels.view,
                                         DiscussionHandoffResultEventInput{
                                             .request_id = handoff.request_id,
                                             .discussion_id = handoff.discussion_id.value(),
                                             .ok = true,
                                             .session_id = session_id.value(),
                                         });
  }
  if (initiating_discussion_still_open) {
    manager.set_open_discussion(std::nullopt);
  }
  if (disc_persisted && ledger_persisted && warning_detail.empty()) {
    if (handoff.autopilot_initiated) {
      manager.set_status_notice("Autopilot launched " +
                                std::string(agent_provider_display_name(handoff.provider)) + " (" +
                                session_id.value() + ") -- will auto-review diff when finished.");
    } else {
      manager.set_status_notice("Handed off to " +
                                std::string(agent_provider_display_name(handoff.provider)) + " (" +
                                session_id.value() + ")");
    }
  } else {
    manager.set_status_notice("Implementer launched (" + session_id.value() +
                              "), but metadata save reported a warning: " + warning_detail);
  }
  queue.sync_from_sources(agent.runtime, manager);
  reload_agent_overlay_if_open(agent, services);
  publish_parent_status(trays, dispatcher, agent, services, channels.status);
  if (!handoff.autopilot_initiated || launched_tray_key == trays.active_id().key() ||
      agent.overlay != nullptr) {
    redraw_active_surface(trays, agent, services, browser_pane_view);
  }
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
    // R13-M4: Preserve trailing-whitespace directory names verbatim; only treat empty or
    // whitespace-only input as requesting server-side active tray resolution.
    std::string workspace_input = action.workspace_path;
    if (base::trim_ascii_whitespace(workspace_input).empty()) {
      workspace_input.clear();
    }
    // R14-M2: Preserve opaque tray keys verbatim (e.g. "worktree:/tmp/project "); only treat
    // empty or whitespace-only tray_key as defaulting to the active tray.
    std::string tray_key = action.tray_key;
    if (base::trim_ascii_whitespace(tray_key).empty()) {
      tray_key.clear();
    }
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
      DiscussionWorkspaceValidation const validated = validate_discussion_workspace_path(
          {.tray_key = tray_key, .tray_label = tray_label, .workspace_path = workspace_input});
      if (!validated.location.has_value()) {
        manager.set_status_notice(validated.error.value_or("Invalid discussion workspace."));
        publish = true;
      } else if (manager.workspace_conflicts_with_store(validated.location->workspace_path)) {
        manager.set_status_notice(
            "Discussion workspace cannot overlap MOE's internal discussion state directory.");
        publish = true;
      } else if (base::trim_ascii_whitespace(action.topic).empty()) {
        manager.set_status_notice("Discussion topic must not be empty.");
        publish = true;
      } else {
        std::optional<DiscussionMode> const parsed_mode = parse_discussion_mode(action.mode);
        if (!parsed_mode.has_value()) {
          manager.set_status_notice("Unsupported discussion mode: '" + action.mode + "'.");
          publish = true;
        } else {
          std::optional<AgentProvider> parsed_manager;
          bool manager_valid = true;
          if (!action.manager_provider.empty()) {
            parsed_manager = parse_discussion_provider(action.manager_provider);
            if (!parsed_manager.has_value()) {
              manager.set_status_notice("Unknown synthesis manager provider: '" +
                                        action.manager_provider + "'.");
              publish = true;
              manager_valid = false;
            }
          } else if (*parsed_mode == DiscussionMode::SYNTHESIS) {
            parsed_manager = AgentProvider::ANTIGRAVITY;
          }

          if (manager_valid) {
            ParsedParticipantsResult parsed_participants =
                parse_participants_list(action.participants);
            if (parsed_participants.error.has_value()) {
              manager.set_status_notice(*parsed_participants.error);
              publish = true;
            } else if (std::optional<std::string> const config_error =
                           validate_discussion_mode_config(*parsed_mode, parsed_manager,
                                                           parsed_participants.participants);
                       config_error.has_value()) {
              manager.set_status_notice(*config_error);
              publish = true;
            } else {
              bool const autopilot_enabled = action.autopilot.value_or(false);
              std::optional<AgentProvider> parsed_autopilot_impl;
              bool autopilot_impl_valid = true;
              if (action.autopilot_implementer.has_value() &&
                  !action.autopilot_implementer->empty()) {
                parsed_autopilot_impl = parse_discussion_provider(*action.autopilot_implementer);
                if (!parsed_autopilot_impl.has_value()) {
                  manager.set_status_notice("Unknown autopilot implementer provider: '" +
                                            *action.autopilot_implementer + "'.");
                  publish = true;
                  autopilot_impl_valid = false;
                } else {
                  bool const eligible =
                      (*parsed_mode == DiscussionMode::SYNTHESIS &&
                       parsed_manager == parsed_autopilot_impl) ||
                      std::ranges::find(parsed_participants.participants, *parsed_autopilot_impl) !=
                          parsed_participants.participants.end();
                  if (!eligible) {
                    manager.set_status_notice(
                        "Autopilot implementer must be one of the discussion's providers.");
                    publish = true;
                    autopilot_impl_valid = false;
                  }
                }
              }
              if (autopilot_impl_valid) {
                if (validated.structural_git_candidate) {
                  services.discussion.pending_creates.push_back(PendingDiscussionCreate{
                      .base_location = *validated.location,
                      .topic = action.topic,
                      .mode = *parsed_mode,
                      .manager_provider = parsed_manager,
                      .participants = std::move(parsed_participants.participants),
                      .ledger_item_id = std::move(ledger_id),
                      .autopilot_enabled = autopilot_enabled,
                      .autopilot_implementer_provider = parsed_autopilot_impl,
                      .open_in_ui = true,
                      .open_discussion_at_request = manager.open_discussion_id(),
                      .active_tray_at_request = trays.active_id().key(),
                      .active_pane_at_request = trays.active_focused_pane_id(),
                      .probe =
                          AsyncGitWorktreeProbe::start(validated.location->workspace_path, true),
                  });
                  manager.set_status_notice("Inspecting workspace...");
                  publish = true;
                } else {
                  DiscussionFinalizeCreateResult const created = finalize_discussion_create(
                      trays, dispatcher, agent, services,
                      DiscussionCreateSpec{
                          .location = *validated.location,
                          .topic = action.topic,
                          .mode = *parsed_mode,
                          .manager_provider = parsed_manager,
                          .participants = std::move(parsed_participants.participants),
                          .ledger_item_id = std::move(ledger_id),
                          .autopilot_enabled = autopilot_enabled,
                          .autopilot_implementer_provider = parsed_autopilot_impl,
                          .open_in_ui = true,
                      },
                      channels);
                  sources_invalidated = created.sources_invalidated || sources_invalidated;
                  redraw = created.redraw || redraw;
                  publish = true;
                }
              }
            }
          }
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
      ++services.user_navigation_epoch;
      publish = true;
    }
  } else if (kind == "refreshDetail") {
    std::optional<DiscussionId> target = parse_discussion_id(action.discussion_id);
    if (!target.has_value()) {
      target = manager.open_discussion_id();
    }
    if (target.has_value()) {
      if (Discussion const* const detail = manager.find(*target); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                     manager.live_progress(*target));
      }
    }
  } else if (kind == "loadDecisions") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_decisions_page_event(
            channels.view, *detail,
            DiscussionDecisionsPageRequest{
                .from_index = action.from_index,
                .from_option_index = action.from_option_index,
                .from_field = action.from_field,
                .from_byte_offset = action.from_byte_offset,
                .max_decisions = action.max_turns,
                .request_id = action.request_id,
                .expected_summary_revision = action.summary_revision,
            });
        if (action.summary_revision != detail->summary_revision) {
          send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
        }
      }
    }
  } else if (kind == "loadHandoffPrompt") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_handoff_prompt_page_event(
            channels.view, *detail,
            DiscussionHandoffPromptPageRequest{
                .field = action.from_field,
                .from_byte_offset = action.from_byte_offset,
                .request_id = action.request_id,
                .expected_summary_revision = action.summary_revision,
            });
        if (action.summary_revision != detail->summary_revision) {
          send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
        }
      }
    }
  } else if (kind == "loadTranscript") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        constexpr std::size_t WIRE_TRANSCRIPT_PAGE_BYTES = static_cast<std::size_t>(48U) * 1024U;
        std::size_t const request_id_wire_overhead =
            std::min<std::size_t>(action.request_id.size(), 128U) * 6U;
        DiscussionTranscriptPage const page = slice_discussion_transcript(
            *detail,
            DiscussionTranscriptPageRequest{
                .from_index = action.from_index,
                .from_prose_byte_offset = action.from_prose_byte_offset,
                .from_aux_continuation = action.from_aux_continuation,
                .from_aux_byte_offset = action.from_aux_byte_offset,
                .max_turns = action.max_turns == 0U ? DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS
                                                    : action.max_turns,
                .max_bytes = WIRE_TRANSCRIPT_PAGE_BYTES,
                .extra_envelope_bytes = request_id_wire_overhead,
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
    } else {
      std::string effective_message = action.message;
      std::vector<std::string> effective_answered_ids;
      effective_answered_ids.reserve(action.answered_decision_ids.size());
      bool options_valid = true;
      Discussion const* const target_disc = manager.find(*id);
      if (target_disc == nullptr) {
        emit_nudge_error("Discussion not found.");
        options_valid = false;
      } else {
        // R6-H6: Validate every browser-supplied answeredDecisionId before persistence so invalid
        // control characters or stale/non-open decision IDs can NEVER be written to the store!
        for (std::string const& raw_ans_id : action.answered_decision_ids) {
          if (!is_valid_discussion_identifier(raw_ans_id)) {
            emit_nudge_error("Invalid decision ID in answeredDecisionIds.");
            options_valid = false;
            break;
          }
          bool const is_open = std::ranges::any_of(
              target_disc->batched_user_decisions,
              [&](DiscussionUserDecision const& d) { return d.id == raw_ans_id; });
          if (!is_open) {
            send_discussion_detail_event(channels.view, *target_disc, queue, agent.runtime);
            emit_nudge_error("Answered decision '" + raw_ans_id +
                             "' is no longer open; refresh discussion.");
            options_valid = false;
            break;
          }
          if (std::ranges::find(effective_answered_ids, raw_ans_id) ==
              effective_answered_ids.end()) {
            effective_answered_ids.push_back(raw_ans_id);
          }
        }
      }
      if (options_valid && !action.selected_options.empty()) {
        std::string resolved_lines;
        for (BrowserDiscussionSelectedOptionPayload const& sel : action.selected_options) {
          auto const dec_it = std::ranges::find_if(
              target_disc->batched_user_decisions,
              [&](DiscussionUserDecision const& d) { return d.id == sel.decision_id; });
          if (dec_it == target_disc->batched_user_decisions.end()) {
            send_discussion_detail_event(channels.view, *target_disc, queue, agent.runtime);
            emit_nudge_error("Selected decision '" + sel.decision_id +
                             "' is no longer open; refresh discussion.");
            options_valid = false;
            break;
          }
          if (sel.option_index >= dec_it->options.size()) {
            send_discussion_detail_event(channels.view, *target_disc, queue, agent.runtime);
            emit_nudge_error("Selected option index for decision '" + sel.decision_id +
                             "' is invalid.");
            options_valid = false;
            break;
          }
          // R5-H3: Verify immutable option token against the exact full option text so an
          // option reorder or revision change NEVER silently submits a different choice!
          std::string const expected_token =
              discussion_option_token(dec_it->options[sel.option_index]);
          if (sel.option_token.empty() || sel.option_token != expected_token) {
            send_discussion_detail_event(channels.view, *target_disc, queue, agent.runtime);
            emit_nudge_error("Selected option for decision '" + sel.decision_id +
                             "' changed; please reselect.");
            options_valid = false;
            break;
          }
          if (!resolved_lines.empty()) {
            resolved_lines.push_back('\n');
          }
          resolved_lines += "- " + dec_it->id + ": " + dec_it->options[sel.option_index];
          if (std::ranges::find(effective_answered_ids, dec_it->id) ==
              effective_answered_ids.end()) {
            effective_answered_ids.push_back(dec_it->id);
          }
        }
        if (options_valid) {
          std::string const trimmed_free_text = base::trim_ascii_whitespace(action.message);
          if (trimmed_free_text.empty()) {
            effective_message = std::move(resolved_lines);
          } else {
            effective_message = resolved_lines + "\n\n" + trimmed_free_text;
          }
        }
      }
      if (options_valid) {
        if (manager.nudge(*id, std::move(effective_message), effective_answered_ids, now)) {
          invalidate_pending_handoffs_for_discussion(
              trays, dispatcher, agent, services, *id,
              "Discussion nudged before pending handoff launched; refresh preview.", channels);
          reload_agent_overlay_if_open(agent, services);
          if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
            send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                         manager.live_progress(*id));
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
      }
    }
  } else if (kind == "pause") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.pause(*id)) {
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                     manager.live_progress(*id));
      }
      publish = true;
    }
  } else if (kind == "resume") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.resume(*id, now)) {
      invalidate_pending_handoffs_for_discussion(
          trays, dispatcher, agent, services, *id,
          "Discussion resumed before pending handoff launched; refresh preview.", channels);
      if (!manager.has_in_flight_worker(*id)) {
        static_cast<void>(
            maybe_run_autopilot_step(trays, dispatcher, agent, services, *id, channels, true));
      }
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                     manager.live_progress(*id));
      }
      publish = true;
    }
  } else if (kind == "setAutopilot") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      Discussion const* const existing = manager.find(*id);
      if (existing != nullptr && existing->state != AgentSessionState::ARCHIVED) {
        DiscussionAutopilotUpdate update{
            .enabled = action.autopilot.value_or(existing->autopilot_enabled),
            .update_implementer_provider = action.autopilot_implementer.has_value(),
            .implementer_provider = std::nullopt,
        };
        bool impl_valid = true;
        if (action.autopilot_implementer.has_value() && !action.autopilot_implementer->empty()) {
          update.implementer_provider = parse_discussion_provider(*action.autopilot_implementer);
          if (!update.implementer_provider.has_value()) {
            manager.set_status_notice("Unknown autopilot implementer provider: '" +
                                      *action.autopilot_implementer + "'.");
            impl_valid = false;
            publish = true;
          }
        }
        if (impl_valid && manager.set_autopilot(*id, update, now)) {
          if (update.enabled) {
            static_cast<void>(
                maybe_run_autopilot_step(trays, dispatcher, agent, services, *id, channels, true));
          }
          queue.sync_from_sources(agent.runtime, manager);
          reload_agent_overlay_if_open(agent, services);
          if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
            send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                         manager.live_progress(*id));
          }
          redraw = agent.overlay != nullptr;
          publish = true;
        } else if (impl_valid) {
          publish = true;
        }
      }
    }
  } else if (kind == "cancel") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.cancel_active_turn(*id, now)) {
      invalidate_pending_handoffs_for_discussion(
          trays, dispatcher, agent, services, *id,
          "Discussion changed before pending handoff launched; refresh preview.", channels);
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                     manager.live_progress(*id));
      }
      publish = true;
    }
  } else if (kind == "retry") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value() && manager.retry(*id, now)) {
      invalidate_pending_handoffs_for_discussion(
          trays, dispatcher, agent, services, *id,
          "Discussion retried before pending handoff launched; refresh preview.", channels);
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                     manager.live_progress(*id));
      }
      publish = true;
    }
  } else if (kind == "archive") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      agent.runtime.cancel_archive_confirmation();
      AgentArchiveOutcome const outcome = manager.request_archive(*id, now);
      if (outcome == AgentArchiveOutcome::ARCHIVED) {
        invalidate_pending_handoffs_for_discussion(
            trays, dispatcher, agent, services, *id,
            "Discussion was archived before pending handoff launched.", channels);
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
      if (action.confirmed) {
        invalidate_pending_handoffs_for_discussion(
            trays, dispatcher, agent, services, *expected_id,
            "Discussion was archived before pending handoff launched.", channels);
      }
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
  } else if (kind == "reviewDiff") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      std::optional<std::string> test_output;
      if (!base::trim_ascii_whitespace(action.test_output).empty()) {
        test_output = action.test_output;
      }
      CodingReviewStartResult const started =
          manager.start_coding_review(*id, std::move(test_output), now);
      if (!started.checkpoint_id.has_value()) {
        manager.set_status_notice(started.error.value_or("Unable to start coding diff review."));
      } else {
        queue.sync_from_sources(agent.runtime, manager);
        reload_agent_overlay_if_open(agent, services);
        redraw = agent.overlay != nullptr;
      }
      if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, queue, agent.runtime,
                                     manager.live_progress(*id));
      }
      publish = true;
    }
  } else if (kind == "sendReviewFindings") {
    if (std::optional<DiscussionId> const id = parse_discussion_id(action.discussion_id);
        id.has_value()) {
      Discussion const* const existing = manager.find(*id);
      CodingReviewCheckpoint const* const checkpoint =
          existing != nullptr ? latest_review_checkpoint(*existing) : nullptr;
      if (existing == nullptr || checkpoint == nullptr) {
        manager.set_status_notice("No active coding review checkpoint found to deliver.");
        publish = true;
      } else if ((!action.checkpoint_id.empty() &&
                  action.checkpoint_id != checkpoint->id.value()) ||
                 (action.pass_number != 0U && action.pass_number != checkpoint->pass_number)) {
        manager.set_status_notice(
            "Review checkpoint or pass changed before delivery -- inspect the latest review.");
        send_discussion_detail_event(channels.view, *existing, queue, agent.runtime);
        publish = true;
      } else if (checkpoint->status != ReviewCheckpointStatus::FINDINGS_READY) {
        manager.set_status_notice("Review findings are not ready to send for this checkpoint.");
        send_discussion_detail_event(channels.view, *existing, queue, agent.runtime);
        publish = true;
      } else {
        ReviewFindingsDeliveryAttempt const attempt = deliver_review_findings_to_live_implementer(
            trays, agent, services, *id, checkpoint->id, checkpoint->pass_number,
            /*require_idle_implementer=*/false, now, channels);
        if (!attempt.delivered && attempt.error.has_value()) {
          manager.set_status_notice(*attempt.error);
        }
        if (attempt.changed) {
          queue.sync_from_sources(agent.runtime, manager);
          reload_agent_overlay_if_open(agent, services);
          redraw = agent.overlay != nullptr;
        }
        if (Discussion const* const detail = manager.find(*id); detail != nullptr) {
          send_discussion_detail_event(channels.view, *detail, queue, agent.runtime);
        }
        publish = true;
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

        std::vector<AgentProvider> const eligible_providers =
            discussion_eligible_providers(snapshot);
        if (!chosen.has_value() ||
            std::ranges::find(eligible_providers, *chosen) == eligible_providers.end()) {
          fail_handoff("Select one of the discussion providers as implementer.");
        } else if (action.prompt.find('\0') != std::string::npos) {
          fail_handoff("Handoff prompt must not contain embedded NUL bytes.");
        } else if (action.prompt.size() > MAX_EXECVE_AGENT_PROMPT_BYTES) {
          fail_handoff("Handoff prompt exceeds the 120 KiB exact direct-delivery limit (" +
                       std::to_string(action.prompt.size()) + " bytes; maximum " +
                       std::to_string(MAX_EXECVE_AGENT_PROMPT_BYTES) + " bytes).");
        } else if (base::trim_ascii_whitespace(action.prompt).empty()) {
          fail_handoff("Handoff prompt must not be empty.");
        } else if (has_live_implementer && !action.allow_replace_live_implementer) {
          send_discussion_detail_event(channels.view, snapshot, queue, agent.runtime);
          fail_handoff("Discussion already has a live implementer (" +
                       snapshot.bound_implementer_session_id->value() +
                       "); confirm replacement before launching a new one.");
        } else if (has_pending_handoff_for_discussion(agent, snapshot.id)) {
          fail_handoff("Handoff is already in progress for this discussion.");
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
            PendingDiscussionHandoffInfo handoff_info{
                .discussion_id = snapshot.id,
                .request_id = action.request_id,
                .provider = *chosen,
                .approved_prompt = approved_prompt,
                .approved_summary_revision = snapshot.summary_revision,
                .allow_replace_live_implementer = action.allow_replace_live_implementer,
                .ledger_item_id = snapshot.ledger_item_id,
                .initiating_navigation_epoch = services.user_navigation_epoch,
            };
            AgentLaunchResult const launched = launch_agent_in_tray(
                trays, dispatcher, agent, services, launch_tray_key, *chosen, approved_prompt,
                channels, std::move(provenance), snapshot.location.workspace_path, handoff_info);
            sources_invalidated = launched.sources_invalidated || sources_invalidated;
            redraw = launched.redraw || redraw;

            if (launched.pending) {
              manager.set_status_notice("Starting implementer...");
              publish = true;
            } else if (!launched.launched || !launched.session_id.has_value()) {
              fail_handoff(
                  launched.error.value_or("Failed to launch implementer agent for handoff."));
            } else {
              finalize_discussion_handoff_launch(trays, dispatcher, agent, services, handoff_info,
                                                 launched.tray_key, launched.pane_id,
                                                 *launched.session_id, channels, true);
              sources_invalidated = true;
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
  DiscussionWorkspaceValidation const validated = validate_discussion_workspace_path(
      {.tray_key = tray_key, .tray_label = tray_label, .workspace_path = workspace_str});
  if (!validated.location.has_value()) {
    TrayAgentSpawnResult err;
    err.ok = false;
    err.error = validated.error.value_or("Invalid discussion workspace.");
    return err;
  }
  if (services.discussion.manager.workspace_conflicts_with_store(
          validated.location->workspace_path)) {
    TrayAgentSpawnResult err;
    err.ok = false;
    err.error = "Discussion workspace cannot overlap MOE's internal discussion state directory.";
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

  DiscussionMode const mode = DiscussionMode::SYNTHESIS;
  std::optional<AgentProvider> const manager_provider = AgentProvider::ANTIGRAVITY;
  std::vector<AgentProvider> participants{AgentProvider::ANTIGRAVITY, AgentProvider::CODEX};
  if (validated.structural_git_candidate) {
    services.discussion.pending_creates.push_back(PendingDiscussionCreate{
        .base_location = *validated.location,
        .topic = std::move(topic),
        .mode = mode,
        .manager_provider = manager_provider,
        .participants = std::move(participants),
        .ledger_item_id = valid_ledger_id,
        .open_in_ui = request.focus,
        .open_discussion_at_request = services.discussion.manager.open_discussion_id(),
        .active_tray_at_request = trays.active_id().key(),
        .active_pane_at_request = trays.active_focused_pane_id(),
        .probe = AsyncGitWorktreeProbe::start(validated.location->workspace_path, true),
    });
    services.discussion.manager.set_status_notice("Inspecting workspace...");
    return TrayAgentSpawnResult{
        .ok = true,
        .status = "starting",
        .tray_key = validated.location->tray_key,
        .branch = request.branch,
        .worktree_path = validated.location->workspace_path.string(),
        .session_id = {},
        .discussion_id = {},
        .ledger_item_id = request.ledger_item_id.value_or(std::string{}),
        .error = {},
        .sources_invalidated = true,
        .redraw = false,
    };
  }

  DiscussionFinalizeCreateResult const created =
      finalize_discussion_create(trays, dispatcher, agent, services,
                                 DiscussionCreateSpec{
                                     .location = *validated.location,
                                     .topic = std::move(topic),
                                     .mode = mode,
                                     .manager_provider = manager_provider,
                                     .participants = std::move(participants),
                                     .ledger_item_id = valid_ledger_id,
                                     .open_in_ui = request.focus,
                                 },
                                 channels);
  if (!created.id.has_value()) {
    TrayAgentSpawnResult err;
    err.ok = false;
    err.error = created.error.value_or("Failed to start discussion.");
    return err;
  }

  return TrayAgentSpawnResult{
      .ok = true,
      .status = "started",
      .tray_key = validated.location->tray_key,
      .branch = request.branch,
      .worktree_path = validated.location->workspace_path.string(),
      .session_id = {},
      .discussion_id = created.id->value(),
      .ledger_item_id = request.ledger_item_id.value_or(std::string{}),
      .error = {},
      .sources_invalidated = true,
      .redraw = created.redraw,
  };
}

IpcJsonResult handle_workspace_review_reply_ipc(TrayManager const& trays, AgentContext const& agent,
                                                WorkspaceServices& services,
                                                ReviewReplyIpcRequest const& request,
                                                ParentChannels const channels,
                                                bool& review_updated) {
  static_cast<void>(trays);
  if (!is_valid_agent_identifier(request.session_id)) {
    return {.ok = false, .json = {}, .error = "invalid session_id"};
  }
  if (!is_valid_discussion_identifier(request.checkpoint_id)) {
    return {.ok = false, .json = {}, .error = "invalid checkpoint_id"};
  }
  std::optional<ReviewReplyKind> kind;
  if (request.kind == "fixed") {
    kind = ReviewReplyKind::FIXED;
  } else if (request.kind == "rebuttal") {
    kind = ReviewReplyKind::REBUTTAL;
  } else if (request.kind == "need_user") {
    kind = ReviewReplyKind::NEED_USER;
  } else {
    return {.ok = false, .json = {}, .error = "invalid review_reply kind"};
  }

  std::vector<ReviewFindingStance> stances;
  stances.reserve(request.finding_stances.size());
  for (ReviewFindingStanceIpcEntry const& entry : request.finding_stances) {
    if (!is_valid_discussion_identifier(entry.finding_id) || entry.resolution_revision == 0U) {
      return {.ok = false, .json = {}, .error = "invalid finding stance identifier or revision"};
    }
    DiscussionPointStanceKind stance_kind = DiscussionPointStanceKind::SUPPORT;
    if (entry.stance == "support") {
      stance_kind = DiscussionPointStanceKind::SUPPORT;
    } else if (entry.stance == "dissent") {
      stance_kind = DiscussionPointStanceKind::DISSENT;
    } else {
      return {.ok = false, .json = {}, .error = "invalid finding stance value"};
    }
    stances.push_back(ReviewFindingStance{
        .finding_id = entry.finding_id,
        .resolution_revision = entry.resolution_revision,
        .stance = stance_kind,
        .rationale = entry.rationale,
    });
  }

  ImplementerReviewReplyInput input{
      .session_id = AgentSessionId(request.session_id),
      .checkpoint_id = CheckpointId(request.checkpoint_id),
      .pass_number = request.pass_number,
      .kind = *kind,
      .summary = request.summary,
      .finding_stances = std::move(stances),
      .refs = request.refs,
      .tests_run = request.tests_run,
  };
  DiscussionManager::ReviewReplyDispatchResult const res =
      services.discussion.manager.handle_implementer_review_reply(std::move(input),
                                                                  current_discussion_timestamp());
  if (res.updated_discussion_id.has_value()) {
    services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
    if (services.discussion.manager.open_discussion_id() == res.updated_discussion_id) {
      if (Discussion const* const detail =
              services.discussion.manager.find(*res.updated_discussion_id);
          detail != nullptr) {
        send_discussion_detail_event(channels.view, *detail, services.discussion.queue,
                                     agent.runtime);
      }
    }
    review_updated = true;
  }
  return {.ok = res.ok, .json = res.text, .error = res.error};
}

}  // namespace moe::parent
