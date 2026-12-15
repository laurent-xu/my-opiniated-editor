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
#include "src/parent/discussion/discussion_snapshot.h"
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
    TrayManager& trays, AgentContext& agent, AgentSessionLocation const& location,
    std::optional<AgentSessionId> const& archived_session_id = std::nullopt) {
  if (agent.runtime.find_active_for_pane(location.tray_key, location.pane_id) != nullptr) {
    return {};
  }
  // R14-H4 + R15-H2: Trigger confirmed verified-launch supervisor cleanup BEFORE trays.close_pane()
  // tears down the PTY, scoped strictly to the originating session so a stale verified-launch
  // record on a reused pane never suppresses generic foreground cleanup for a subsequent ordinary
  // agent while still protecting unrelated foreground commands after a verified launch exits.
  std::optional<CommittedLaunchIdentity> confirmed_launch;
  bool belonged_to_verified_launch = false;
  if (archived_session_id.has_value()) {
    if (auto const it = agent.confirmed_verified_launches.find(archived_session_id->value());
        it != agent.confirmed_verified_launches.end()) {
      confirmed_launch = it->second;
      belonged_to_verified_launch = true;
      agent.confirmed_verified_launches.erase(it);
    }
  }
  if (auto const pane_it =
          agent.confirmed_verified_launches_by_pane.find({location.tray_key, location.pane_id});
      pane_it != agent.confirmed_verified_launches_by_pane.end()) {
    bool const matches_archived_session =
        !archived_session_id.has_value() ||
        pane_it->second.session_id == archived_session_id->value();
    if (matches_archived_session) {
      if (!confirmed_launch.has_value()) {
        confirmed_launch = pane_it->second.identity;
        belonged_to_verified_launch = archived_session_id.has_value();
      }
      agent.confirmed_verified_launches_by_pane.erase(pane_it);
    } else {
      AgentSession const* const owner =
          is_valid_agent_identifier(pane_it->second.session_id)
              ? agent.runtime.find(AgentSessionId(pane_it->second.session_id))
              : nullptr;
      if (owner == nullptr || owner->state == AgentSessionState::ARCHIVED ||
          owner->state == AgentSessionState::CLOSED) {
        agent.confirmed_verified_launches.erase(pane_it->second.session_id);
        agent.confirmed_verified_launches_by_pane.erase(pane_it);
      }
    }
  }
  bool signaled_verified_launch = false;
  if (confirmed_launch.has_value()) {
    signaled_verified_launch =
        terminate_committed_verified_launch(trays, agent, location.tray_key, location.pane_id,
                                            *confirmed_launch, ARCHIVE_STOP_GRACE_PERIOD);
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
  if (!signaled_verified_launch && !belonged_to_verified_launch) {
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

std::vector<std::string> wrap_command_verified_launch(std::filesystem::path const& parent_exe,
                                                      VerifiedLaunchPaths const& paths,
                                                      std::vector<std::string> command) {
  std::vector<std::string> wrapped;
  wrapped.reserve(command.size() + 8U);
  wrapped.push_back(parent_exe.string());
  wrapped.emplace_back("--verified-launch");
  wrapped.push_back(paths.ticket_file.string());
  wrapped.push_back(paths.claimed_file.string());
  wrapped.push_back(paths.committed_file.string());
  wrapped.push_back(paths.status_file.string());
  wrapped.push_back(paths.directory.string());
  wrapped.emplace_back("--");
  wrapped.insert(wrapped.end(), std::make_move_iterator(command.begin()),
                 std::make_move_iterator(command.end()));
  return wrapped;
}

void cleanup_verified_launch_files(VerifiedLaunchPaths const& paths) noexcept {
  std::error_code ignored;
  std::filesystem::remove(paths.ticket_file, ignored);
  std::filesystem::remove(paths.claimed_file, ignored);
  std::filesystem::remove(paths.committed_file, ignored);
  std::filesystem::remove(paths.committed_file.string() + ".ack", ignored);
  std::filesystem::remove(paths.status_file, ignored);
  std::filesystem::remove(paths.status_file.string() + ".tmp", ignored);
}

std::string read_launch_status_file_nonblocking(std::filesystem::path const& status_file) {
  std::ifstream input(status_file, std::ios::binary);
  std::string content;
  if (input.is_open() && std::getline(input, content)) {
    return base::trim_ascii_whitespace(std::move(content));
  }
  return {};
}

std::optional<CommittedLaunchIdentity> read_committed_launch_identity_nonblocking(
    std::filesystem::path const& committed_file) {
  std::string const raw = read_launch_status_file_nonblocking(committed_file);
  if (raw.empty()) {
    return std::nullopt;
  }
  std::string_view view(raw);
  auto next_token = [&view]() -> std::string_view {
    while (!view.empty() && (view.front() == ' ' || view.front() == '\t')) {
      view.remove_prefix(1U);
    }
    std::size_t const sep = view.find_first_of(" \t");
    if (sep == std::string_view::npos) {
      std::string_view const tok = view;
      view = {};
      return tok;
    }
    std::string_view const tok = view.substr(0U, sep);
    view.remove_prefix(sep + 1U);
    return tok;
  };
  std::string_view const pgid_tok = next_token();
  pid_t pgid_val = 0;
  auto const [pg_ptr, pg_ec] =
      std::from_chars(pgid_tok.data(), pgid_tok.data() + pgid_tok.size(), pgid_val);
  if (pg_ec != std::errc{} || pg_ptr != pgid_tok.data() + pgid_tok.size() || pgid_val <= 0) {
    return std::nullopt;
  }
  CommittedLaunchIdentity identity{.process_group = base::ProcessId(pgid_val)};
  std::string_view const pid_tok = next_token();
  std::string_view const start_tok = next_token();
  if (!pid_tok.empty() && !start_tok.empty()) {
    pid_t pid_val = 0;
    std::uint64_t start_val = 0U;
    auto const [p_ptr, p_ec] =
        std::from_chars(pid_tok.data(), pid_tok.data() + pid_tok.size(), pid_val);
    auto const [s_ptr, s_ec] =
        std::from_chars(start_tok.data(), start_tok.data() + start_tok.size(), start_val);
    if (p_ec == std::errc{} && p_ptr == pid_tok.data() + pid_tok.size() && pid_val > 0 &&
        s_ec == std::errc{} && s_ptr == start_tok.data() + start_tok.size()) {
      identity.supervisor_pid = base::ProcessId(pid_val);
      identity.supervisor_starttime = start_val;
    }
  }
  return identity;
}

bool supervisor_identity_still_matches(CommittedLaunchIdentity const& identity) noexcept {
  if (!identity.supervisor_pid.has_value() || !identity.supervisor_starttime.has_value()) {
    return false;
  }
  std::optional<ProcStatIdentity> const stat = read_proc_stat_identity(*identity.supervisor_pid);
  if (!stat.has_value() || stat->state == 'Z' || stat->state == 'X') {
    return false;
  }
  return stat->starttime == *identity.supervisor_starttime && stat->pgrp == identity.process_group;
}

std::string format_verified_launch_error(std::string_view const launch_status,
                                         std::filesystem::path const& workspace_path) {
  if (launch_status == "unconfirmed_clean_exit") {
    return "Handoff failed: command exited cleanly (status 0) without recognized provider hook "
           "confirmation";
  }
  if (launch_status.starts_with("cd_fail:")) {
    return "Handoff failed: unable to enter workspace directory " + workspace_path.string() + " (" +
           std::string(launch_status.substr(8U)) + ")";
  }
  if (launch_status.starts_with("exec_fail:")) {
    return "Handoff failed: unable to start implementer (" +
           std::string(launch_status.substr(10U)) + ")";
  }
  return "Handoff interrupted before implementer started";
}

void rollback_unverified_launch_session(
    AgentContext& agent, AgentSessionId const& session_id,
    std::optional<std::filesystem::path> const& owned_prompt_file,
    bool const allow_identified = false) noexcept {
  cleanup_owned_prompt_file(owned_prompt_file);
  try {
    agent.runtime.rollback_launch(session_id, allow_identified);
  } catch (std::exception const& rollback_error) {
    std::cerr << "workspace_parent: rollback launch failed: " << rollback_error.what() << '\n';
  }
}

bool pane_has_pending_launch(AgentContext const& agent, std::string_view const tray_key,
                             PaneId const pane_id) {
  return std::ranges::any_of(agent.pending_launches, [&](PendingAgentLaunch const& pending) {
    return pending.tray_key == tray_key && pending.pane_id == pane_id;
  });
}

void mark_review_delivery_aborted(AgentContext const& agent, DiscussionContext* const disc_ctx,
                                  PendingReviewDeliveryGuard const& guard, std::string reason,
                                  std::optional<base::FileDescriptor> const view_descriptor,
                                  bool& state_changed) {
  if (disc_ctx == nullptr) {
    return;
  }
  if (disc_ctx->manager.mark_review_stale(guard.discussion_id, guard.checkpoint_id,
                                          guard.pass_number, std::move(reason),
                                          current_discussion_timestamp())) {
    disc_ctx->queue.sync_from_sources(agent.runtime, disc_ctx->manager);
    if (disc_ctx->manager.open_discussion_id() == guard.discussion_id) {
      if (Discussion const* const updated = disc_ctx->manager.find(guard.discussion_id);
          updated != nullptr) {
        send_discussion_detail_event(view_descriptor, *updated, disc_ctx->queue, agent.runtime);
      }
    }
    state_changed = true;
  }
}

bool revalidate_review_delivery_guard(AgentContext const& agent, DiscussionContext* const disc_ctx,
                                      PendingReviewDeliveryGuard const& guard,
                                      std::optional<base::FileDescriptor> const view_descriptor,
                                      bool& state_changed) {
  if (disc_ctx == nullptr) {
    return true;
  }
  Discussion const* const disc = disc_ctx->manager.find(guard.discussion_id);
  if (disc == nullptr || disc->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  CodingReviewCheckpoint const* const latest = latest_review_checkpoint(*disc);
  if (latest == nullptr || latest->id != guard.checkpoint_id ||
      latest->pass_number != guard.pass_number ||
      latest->status != ReviewCheckpointStatus::AWAITING_IMPLEMENTER) {
    return false;
  }
  DiscussionSnapshotCaptureResult const snap =
      capture_discussion_snapshot(DiscussionSnapshotRequest{
          .workspace_path = disc->location.workspace_path,
          .explicit_base_commit = disc->explicit_diff_base,
          .implementer_start_commit = disc->implementer_start_commit,
      });
  if (snap.snapshot.has_value() && snap.snapshot->fingerprint == guard.expected_fingerprint) {
    return true;
  }
  mark_review_delivery_aborted(
      agent, disc_ctx, guard,
      "Workspace changed before review findings delivery completed -- run Review diff again.",
      view_descriptor, state_changed);
  return false;
}

void record_completed_agent_ledger_dispatch(AgentContext& agent, WorkspaceServices& services,
                                            std::optional<LedgerDispatchMode> const dispatch_mode,
                                            std::optional<std::string> const& ledger_item_id,
                                            AgentProvider const provider,
                                            std::string_view const tray_key,
                                            AgentSessionId const& session_id,
                                            ParentChannels const channels) {
  if (!dispatch_mode.has_value() || !ledger_item_id.has_value() ||
      !is_valid_ledger_item_id(*ledger_item_id)) {
    return;
  }
  LedgerMutationResult const res = services.ledger.manager.record_dispatch(
      LedgerDispatchRecord{
          .id = LedgerItemId(*ledger_item_id),
          .mode = *dispatch_mode,
          .provider = std::string(agent_provider_wire_name(provider)),
          .tray_key = std::string(tray_key),
          .session_id = session_id.value(),
      },
      current_ledger_timestamp_ms());
  if (!res.ok) {
    agent.runtime.set_status_notice(
        "Agent launched (" + session_id.value() +
        "), but ledger link save failed: " + res.error.value_or("record_dispatch returned false"));
  } else {
    send_ledger_snapshot_event(channels.view, services.ledger.manager);
  }
}

struct PreparedPaneLaunchOutcome {
  bool launched = false;
  bool waiting_verified = false;
  std::optional<AgentSessionId> session_id = std::nullopt;
  std::optional<std::filesystem::path> owned_prompt_file = std::nullopt;
  std::optional<VerifiedLaunchPaths> verified_paths = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

PreparedPaneLaunchOutcome dispatch_agent_on_ready_pane(
    TrayManager& trays, AgentContext& agent, WorkspaceServices const& services,
    std::string_view const tray_key, PaneId const pane_id, AgentProvider const provider,
    std::optional<std::string> initial_prompt, AgentLaunchProvenance provenance,
    std::optional<std::filesystem::path> const& working_directory_override) {
  PreparedPaneLaunchOutcome outcome;
  std::optional<AgentSessionId> created_session_id;
  std::optional<std::filesystem::path> owned_prompt_file;
  std::optional<VerifiedLaunchPaths> verified_paths;
  try {
    std::optional<AgentSessionLocation> loc =
        resolve_pane_location(trays, services, tray_key, pane_id);
    if (!loc.has_value()) {
      outcome.error = "Unable to resolve destination pane";
      return outcome;
    }
    if (working_directory_override.has_value() && !working_directory_override->empty()) {
      loc->workspace_path = *working_directory_override;
    }
    AgentLaunchPlan const plan = agent.runtime.prepare_launch(
        provider, *loc, trays.pane_is_prompt_ready(tray_key, pane_id), *agent.event_channel,
        current_agent_timestamp(), std::move(initial_prompt), std::move(provenance));
    owned_prompt_file = plan.owned_prompt_file;
    if (!plan.session_id.has_value()) {
      cleanup_owned_prompt_file(owned_prompt_file);
      owned_prompt_file.reset();
      outcome.error = plan.error;
      return outcome;
    }
    created_session_id = *plan.session_id;

    bool const verify_launch =
        working_directory_override.has_value() && !working_directory_override->empty();
    std::vector<std::string> exec_command = plan.command;
    if (verify_launch) {
      try {
        std::filesystem::path const ticket_file = base::create_private_temp_file(
            base::default_user_private_directory("moe-verified-launch"), "ticket", "1");
        verified_paths = VerifiedLaunchPaths{
            .ticket_file = ticket_file,
            .claimed_file = std::filesystem::path(ticket_file.string() + ".claimed"),
            .committed_file = std::filesystem::path(ticket_file.string() + ".committed"),
            .status_file = std::filesystem::path(ticket_file.string() + ".status"),
            .directory = loc->workspace_path,
        };
        exec_command =
            wrap_command_verified_launch(services.parent_executable, *verified_paths, plan.command);
      } catch (std::exception const& error) {
        if (verified_paths.has_value()) {
          cleanup_verified_launch_files(*verified_paths);
          verified_paths.reset();
        }
        rollback_unverified_launch_session(agent, *created_session_id, owned_prompt_file);
        created_session_id.reset();
        owned_prompt_file.reset();
        outcome.error = std::string("Failed to prepare verified launch: ") + error.what();
        return outcome;
      }
    }
    if (!trays.launch_command_in_pane(loc->tray_key, loc->pane_id, exec_command)) {
      if (verified_paths.has_value()) {
        cleanup_verified_launch_files(*verified_paths);
        verified_paths.reset();
      }
      rollback_unverified_launch_session(agent, *created_session_id, owned_prompt_file);
      created_session_id.reset();
      owned_prompt_file.reset();
      agent.runtime.set_status_notice("Pane is busy or shell prompt is not ready");
      outcome.error = "Pane is busy or shell prompt is not ready";
      return outcome;
    }

    if (verified_paths.has_value()) {
      outcome.waiting_verified = true;
      outcome.session_id = *created_session_id;
      outcome.owned_prompt_file = std::move(owned_prompt_file);
      outcome.verified_paths = std::move(verified_paths);
      return outcome;
    }

    outcome.launched = true;
    outcome.session_id = *created_session_id;
    return outcome;
  } catch (std::exception const& error) {
    // R10-M2: Exceptional dispatch (e.g. PTY write error) must roll back all prepared resources
    // identically to an ordinary launch_command_in_pane() == false return.
    if (verified_paths.has_value()) {
      cleanup_verified_launch_files(*verified_paths);
    }
    if (created_session_id.has_value()) {
      rollback_unverified_launch_session(agent, *created_session_id, owned_prompt_file);
    } else {
      cleanup_owned_prompt_file(owned_prompt_file);
    }
    outcome.error = std::string("Failed to prepare agent launch: ") + error.what();
    return outcome;
  }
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
    cancel_pending_discussion_creates_for_tray(services, tray_key);
    changed = agent.runtime.archive_tray(tray_key, now) > 0U || changed;
    changed = services.discussion.manager.archive_tray(tray_key, disc_now) > 0U || changed;
  }
  if (extra_removed_tray_key.has_value() && !extra_removed_tray_key->empty()) {
    cancel_pending_discussion_creates_for_tray(services, *extra_removed_tray_key);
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
  for (auto it = agent.confirmed_verified_launches_by_pane.begin();
       it != agent.confirmed_verified_launches_by_pane.end();) {
    if (!trays.has_pane(it->first.first, it->first.second)) {
      static_cast<void>(terminate_committed_verified_launch(trays, agent, it->first.first,
                                                            it->first.second, it->second.identity,
                                                            ARCHIVE_STOP_GRACE_PERIOD));
      agent.confirmed_verified_launches.erase(it->second.session_id);
      it = agent.confirmed_verified_launches_by_pane.erase(it);
      continue;
    }
    AgentSession const* const owner =
        is_valid_agent_identifier(it->second.session_id)
            ? agent.runtime.find(AgentSessionId(it->second.session_id))
            : nullptr;
    bool const owner_inactive = owner == nullptr || owner->state == AgentSessionState::ARCHIVED ||
                                owner->state == AgentSessionState::CLOSED;
    std::optional<base::ProcessId> const current_fg =
        trays.pane_foreground_process_group(it->first.first, it->first.second);
    bool const identity_gone =
        !supervisor_identity_still_matches(it->second.identity) &&
        (!current_fg.has_value() || *current_fg != it->second.identity.process_group);
    if (owner_inactive || identity_gone) {
      if (owner_inactive) {
        agent.confirmed_verified_launches.erase(it->second.session_id);
      }
      it = agent.confirmed_verified_launches_by_pane.erase(it);
    } else {
      ++it;
    }
  }
  std::erase_if(agent.confirmed_verified_launches, [&agent](auto const& entry) {
    if (!is_valid_agent_identifier(entry.first)) {
      return true;
    }
    AgentSession const* const sess = agent.runtime.find(AgentSessionId(entry.first));
    return sess == nullptr || sess->state == AgentSessionState::ARCHIVED ||
           sess->state == AgentSessionState::CLOSED;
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
  std::vector<AgentSessionPickerRow> rows = services.discussion.queue.build_unified_picker_rows(
      agent.runtime, services.discussion.manager, view,
      current_agent_timestamp().milliseconds_since_epoch());
  agent.overlay->reload(view, std::move(rows), keep_id, keep_discussion_id);
}

bool has_pending_verified_launch_for_pane(AgentContext const& agent,
                                          std::string_view const tray_key, PaneId const pane_id) {
  return std::ranges::any_of(agent.pending_launches, [&](PendingAgentLaunch const& pending) {
    return pending.tray_key == tray_key && pending.pane_id == pane_id &&
           (pending.phase == PendingAgentLaunchPhase::WAITING_FOR_VERIFIED_LAUNCH ||
            pending.phase == PendingAgentLaunchPhase::WAITING_FOR_COMMITTED_STATUS);
  });
}

bool has_pending_handoff_for_discussion(AgentContext const& agent,
                                        DiscussionId const& discussion_id) {
  return std::ranges::any_of(agent.pending_launches, [&](PendingAgentLaunch const& pending) {
    return pending.handoff.has_value() && pending.handoff->discussion_id == discussion_id;
  });
}

void invalidate_pending_handoffs_for_discussion(TrayManager const& trays,
                                                ParentCommandDispatcher const& dispatcher,
                                                AgentContext& agent, WorkspaceServices& services,
                                                DiscussionId const& discussion_id,
                                                std::string const& reason,
                                                ParentChannels const channels) {
  std::size_t index = 0U;
  while (index < agent.pending_launches.size()) {
    PendingAgentLaunch& pending = agent.pending_launches[index];
    if (pending.kind != PendingAgentLaunchKind::DISCUSSION_HANDOFF ||
        !pending.handoff.has_value() || pending.handoff->discussion_id != discussion_id) {
      ++index;
      continue;
    }
    if (pending.phase == PendingAgentLaunchPhase::WAITING_FOR_PROMPT) {
      PendingDiscussionHandoffInfo const handoff = *pending.handoff;
      agent.pending_launches.erase(agent.pending_launches.begin() +
                                   static_cast<std::ptrdiff_t>(index));
      fail_discussion_handoff_launch(trays, dispatcher, agent, services, handoff, reason, channels);
      continue;
    }
    if (pending.phase == PendingAgentLaunchPhase::WAITING_FOR_VERIFIED_LAUNCH &&
        pending.verified_paths.has_value()) {
      bool revoked = ::unlink(pending.verified_paths->ticket_file.c_str()) == 0;
      if (!revoked && errno == ENOENT) {
        revoked = ::unlink(pending.verified_paths->claimed_file.c_str()) == 0;
      }
      if (revoked) {
        PendingAgentLaunch failed = std::move(pending);
        agent.pending_launches.erase(agent.pending_launches.begin() +
                                     static_cast<std::ptrdiff_t>(index));
        cleanup_verified_launch_files(*failed.verified_paths);
        if (failed.launched_session_id.has_value()) {
          rollback_unverified_launch_session(agent, *failed.launched_session_id,
                                             failed.owned_prompt_file);
          reload_agent_overlay_if_open(agent, services);
        }
        fail_discussion_handoff_launch(trays, dispatcher, agent, services, *failed.handoff, reason,
                                       channels);
        continue;
      }
    }
    // Already committed/in-flight past Phase 2: mark invalidated so completion never binds a stale
    // prompt onto a newer or archived revision.
    pending.handoff->invalidated_reason = reason;
    ++index;
  }
}

void invalidate_pending_handoffs_for_inactive_discussions(TrayManager const& trays,
                                                          ParentCommandDispatcher const& dispatcher,
                                                          AgentContext& agent,
                                                          WorkspaceServices& services,
                                                          ParentChannels const channels) {
  std::vector<DiscussionId> inactive_ids;
  for (PendingAgentLaunch const& pending : agent.pending_launches) {
    if (pending.kind != PendingAgentLaunchKind::DISCUSSION_HANDOFF ||
        !pending.handoff.has_value()) {
      continue;
    }
    Discussion const* const disc = services.discussion.manager.find(pending.handoff->discussion_id);
    if (disc == nullptr || disc->state == AgentSessionState::ARCHIVED) {
      if (std::ranges::find(inactive_ids, pending.handoff->discussion_id) == inactive_ids.end()) {
        inactive_ids.push_back(pending.handoff->discussion_id);
      }
    }
  }
  for (DiscussionId const& id : inactive_ids) {
    invalidate_pending_handoffs_for_discussion(
        trays, dispatcher, agent, services, id,
        "Discussion was archived before pending handoff launched.", channels);
  }
}

void enqueue_pending_shell_command(AgentContext& agent, std::string tray_key, PaneId const pane_id,
                                   std::string shell_input) {
  agent.pending_launches.push_back(PendingAgentLaunch{
      .kind = PendingAgentLaunchKind::SHELL_COMMAND,
      .phase = PendingAgentLaunchPhase::WAITING_FOR_PROMPT,
      .tray_key = std::move(tray_key),
      .pane_id = pane_id,
      .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000),
      .provenance = {},
      .resume_workspace_path = {},
      .shell_input = std::move(shell_input),
      .editor_command = {},
      .owned_prompt_file = std::nullopt,
  });
}

void enqueue_pending_editor_command(AgentContext& agent, std::string tray_key, PaneId const pane_id,
                                    std::vector<std::string> command,
                                    std::optional<std::string> notice_on_success) {
  agent.pending_launches.push_back(PendingAgentLaunch{
      .kind = PendingAgentLaunchKind::EDITOR_COMMAND,
      .phase = PendingAgentLaunchPhase::WAITING_FOR_PROMPT,
      .tray_key = std::move(tray_key),
      .pane_id = pane_id,
      .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000),
      .provenance = {},
      .resume_workspace_path = {},
      .shell_input = {},
      .editor_command = std::move(command),
      .editor_notice_on_success = std::move(notice_on_success),
      .owned_prompt_file = std::nullopt,
  });
}

void cancel_pending_agent_launches(AgentContext& agent) {
  for (PendingAgentLaunch& pending : agent.pending_launches) {
    if (pending.verified_paths.has_value()) {
      static_cast<void>(::unlink(pending.verified_paths->ticket_file.c_str()));
      static_cast<void>(::unlink(pending.verified_paths->claimed_file.c_str()));
      cleanup_verified_launch_files(*pending.verified_paths);
    }
    if (pending.launched_session_id.has_value() &&
        pending.phase != PendingAgentLaunchPhase::WAITING_FOR_COMMITTED_STATUS) {
      rollback_unverified_launch_session(agent, *pending.launched_session_id,
                                         pending.owned_prompt_file);
    }
  }
  agent.pending_launches.clear();
}

bool poll_pending_agent_launches(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, WorkspaceServices& services,
                                 ParentChannels const channels, bool const browser_pane_view) {
  if (agent.pending_launches.empty()) {
    return false;
  }
  auto const now = std::chrono::steady_clock::now();
  bool any_changed = false;
  bool any_publish = false;
  bool any_redraw = false;

  // R13-H3: Drain pending provider hook events before inspecting verified launch status files so
  // provider-session collisions are coordinated with parent-owned routing before finalization.
  if (drain_agent_provider_events(trays, agent, services)) {
    any_publish = true;
  }

  std::size_t index = 0U;
  while (index < agent.pending_launches.size()) {
    bool erased_current = false;
    auto erase_current = [&]() {
      if (!erased_current && index < agent.pending_launches.size()) {
        agent.pending_launches.erase(agent.pending_launches.begin() +
                                     static_cast<std::ptrdiff_t>(index));
        erased_current = true;
        any_changed = true;
      }
    };
    try {
      PendingAgentLaunch& pending = agent.pending_launches[index];

      if (pending.phase == PendingAgentLaunchPhase::WAITING_FOR_PROMPT) {
        bool const pane_alive = trays.has_pane(pending.tray_key, pending.pane_id);
        if (!pane_alive || now >= pending.deadline) {
          std::string const err =
              pane_alive ? "Pane shell prompt did not become ready in time" : "Target pane closed";
          if (pending.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
              pending.handoff.has_value()) {
            PendingDiscussionHandoffInfo const handoff = *pending.handoff;
            erase_current();
            fail_discussion_handoff_launch(trays, dispatcher, agent, services, handoff, err,
                                           channels);
          } else if (pending.kind == PendingAgentLaunchKind::RESUME_AGENT &&
                     pending.resume_session_id.has_value()) {
            AgentSessionId const resume_id = *pending.resume_session_id;
            erase_current();
            agent.runtime.mark_resume_failure(resume_id,
                                              AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                              "Resume failed: " + err);
            any_publish = true;
          } else if (pending.kind == PendingAgentLaunchKind::EDITOR_COMMAND) {
            erase_current();
            services.file_search.notice = "Pane is busy or shell prompt is not ready";
            any_publish = true;
          } else {
            erase_current();
            agent.runtime.set_status_notice(err);
            any_publish = true;
          }
          continue;
        }

        if (!trays.pane_is_prompt_ready(pending.tray_key, pending.pane_id) ||
            trays.pane_has_foreground_process(pending.tray_key, pending.pane_id)) {
          ++index;
          continue;
        }

        if (pending.kind == PendingAgentLaunchKind::SHELL_COMMAND) {
          std::string const tray_key = pending.tray_key;
          PaneId const pane_id = pending.pane_id;
          std::string const shell_input = pending.shell_input;
          erase_current();
          static_cast<void>(trays.write_pane_input(tray_key, pane_id, shell_input + "\r"));
          continue;
        }

        if (pending.kind == PendingAgentLaunchKind::EDITOR_COMMAND) {
          std::string const tray_key = pending.tray_key;
          PaneId const pane_id = pending.pane_id;
          std::vector<std::string> const cmd = pending.editor_command;
          std::optional<std::string> const ok_notice = pending.editor_notice_on_success;
          erase_current();
          if (!trays.launch_command_in_pane(tray_key, pane_id, cmd)) {
            services.file_search.notice = "Pane is busy or shell prompt is not ready";
          } else if (ok_notice.has_value()) {
            services.file_search.notice = *ok_notice;
          }
          any_publish = true;
          continue;
        }

        if (pending.kind == PendingAgentLaunchKind::RESUME_AGENT) {
          std::string const tray_key = pending.tray_key;
          PaneId const pane_id = pending.pane_id;
          std::optional<AgentSessionId> const resume_id = pending.resume_session_id;
          std::filesystem::path const resume_ws = pending.resume_workspace_path;
          erase_current();
          if (!resume_id.has_value()) {
            continue;
          }
          std::optional<AgentSessionLocation> target =
              resolve_pane_location(trays, services, tray_key, pane_id);
          if (!target.has_value()) {
            agent.runtime.mark_resume_failure(*resume_id,
                                              AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                              "Resume failed: unable to locate destination pane");
            any_publish = true;
            continue;
          }
          if (!resume_ws.empty()) {
            target->workspace_path = resume_ws;
          }
          bool launched_in_pane = false;
          try {
            AgentResumePlan const plan =
                agent.runtime.prepare_resume(*resume_id, *target, *agent.event_channel);
            if (!plan.error.has_value()) {
              std::vector<std::string> const exec_cmd =
                  wrap_command_in_directory_if_needed(trays, *target, plan.command);
              if (!trays.launch_command_in_pane(target->tray_key, target->pane_id, exec_cmd)) {
                agent.runtime.mark_resume_failure(*resume_id,
                                                  AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                                  "Resume failed: destination pane is busy");
              } else {
                launched_in_pane = true;
              }
            }
          } catch (std::exception const& error) {
            agent.runtime.mark_resume_failure(*resume_id,
                                              AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                              std::string("Resume failed: ") + error.what());
          }
          if (launched_in_pane) {
            try {
              static_cast<void>(
                  agent.runtime.commit_resume(*resume_id, *target, current_agent_timestamp()));
            } catch (std::exception const& error) {
              // R10-H4: Provider already launched in the pane; separate durability failure from
              // provider launch outcome instead of misclassifying as PROVIDER_LAUNCH_FAILED.
              agent.runtime.set_status_notice(
                  std::string("Agent resumed, but failed to persist session state: ") +
                  error.what());
            }
            reload_agent_overlay_if_open(agent, services);
            any_redraw = true;
          }
          any_publish = true;
          continue;
        }

        // NEW_AGENT or DISCUSSION_HANDOFF: revalidate discussion revision before dispatching!
        if (pending.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
            pending.handoff.has_value()) {
          PendingDiscussionHandoffInfo const& ho = *pending.handoff;
          std::optional<std::string> invalid_reason = ho.invalidated_reason;
          if (!invalid_reason.has_value()) {
            Discussion const* const disc = services.discussion.manager.find(ho.discussion_id);
            if (disc == nullptr || disc->state == AgentSessionState::ARCHIVED) {
              invalid_reason = "Discussion was archived before handoff launched.";
            } else if (std::optional<std::string> const ineligible =
                           discussion_handoff_ineligible_reason(*disc);
                       ineligible.has_value()) {
              invalid_reason = *ineligible;
            } else if (ho.approved_summary_revision > 0U &&
                       disc->summary_revision != ho.approved_summary_revision) {
              invalid_reason =
                  "Discussion summary changed while implementer pane was preparing; refresh "
                  "preview.";
            } else if (!ho.allow_replace_live_implementer &&
                       disc->bound_implementer_session_id.has_value()) {
              if (AgentSession const* const bound =
                      agent.runtime.find(*disc->bound_implementer_session_id);
                  bound != nullptr && bound->state != AgentSessionState::ARCHIVED &&
                  bound->state != AgentSessionState::CLOSED) {
                invalid_reason =
                    "Another live implementer is already bound; confirm replacement to retry.";
              }
            }
          }
          if (invalid_reason.has_value()) {
            PendingDiscussionHandoffInfo const handoff = ho;
            erase_current();
            fail_discussion_handoff_launch(trays, dispatcher, agent, services, handoff,
                                           *invalid_reason, channels);
            continue;
          }
        }

        // NEW_AGENT or DISCUSSION_HANDOFF: dispatch now that shell prompt is ready!
        PreparedPaneLaunchOutcome dispatched;
        try {
          dispatched = dispatch_agent_on_ready_pane(
              trays, agent, services, pending.tray_key, pending.pane_id, pending.provider,
              pending.initial_prompt, pending.provenance, pending.working_directory_override);
        } catch (std::exception const& error) {
          dispatched.error = std::string("Failed to launch agent: ") + error.what();
        }
        if (dispatched.waiting_verified && dispatched.session_id.has_value() &&
            dispatched.verified_paths.has_value()) {
          pending.phase = PendingAgentLaunchPhase::WAITING_FOR_VERIFIED_LAUNCH;
          pending.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
          pending.launched_session_id = *dispatched.session_id;
          pending.owned_prompt_file = std::move(dispatched.owned_prompt_file);
          pending.verified_paths = std::move(dispatched.verified_paths);
          any_changed = true;
          ++index;
          continue;
        }
        if (!dispatched.launched || !dispatched.session_id.has_value()) {
          std::string const err = dispatched.error.value_or("Failed to launch agent");
          if (pending.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
              pending.handoff.has_value()) {
            PendingDiscussionHandoffInfo const handoff = *pending.handoff;
            erase_current();
            fail_discussion_handoff_launch(trays, dispatcher, agent, services, handoff, err,
                                           channels);
          } else {
            erase_current();
            agent.runtime.set_status_notice(err);
            any_publish = true;
          }
          continue;
        }

        // Immediate non-verified launch succeeded!
        PendingAgentLaunch completed = std::move(pending);
        erase_current();
        if (completed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
            completed.handoff.has_value()) {
          finalize_discussion_handoff_launch(trays, dispatcher, agent, services, *completed.handoff,
                                             completed.tray_key, completed.pane_id,
                                             *dispatched.session_id, channels, browser_pane_view);
        } else {
          if (completed.success_notice.has_value()) {
            agent.runtime.set_status_notice(*completed.success_notice);
          }
          record_completed_agent_ledger_dispatch(
              agent, services, completed.ledger_dispatch_mode, completed.provenance.ledger_item_id,
              completed.provider, completed.tray_key, *dispatched.session_id, channels);
          services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
          reload_agent_overlay_if_open(agent, services);
          any_publish = true;
          any_redraw = completed.focus_on_complete || agent.overlay != nullptr;
        }
        continue;
      }

      // WAITING_FOR_VERIFIED_LAUNCH or WAITING_FOR_COMMITTED_STATUS:
      if (!pending.verified_paths.has_value() || !pending.launched_session_id.has_value()) {
        erase_current();
        continue;
      }
      std::string const launch_status =
          read_launch_status_file_nonblocking(pending.verified_paths->status_file);
      std::error_code commit_ec;
      bool const committed_exists =
          std::filesystem::exists(pending.verified_paths->committed_file, commit_ec) && !commit_ec;
      if (launch_status == "ok" && committed_exists) {
        // R13-H3: The forwarder writes & closes MOE_AGENT_EVENT_SOCKET strictly before writing the
        // ack FIFO token that lets the supervisor publish "ok". Re-drain here so the confirming
        // hook is guaranteed to have been routed before checking collisions or finalizing handoff.
        std::vector<DiscussionId> autopilot_candidates;
        if (drain_agent_provider_events(trays, agent, services, channels.view,
                                        &autopilot_candidates)) {
          any_publish = true;
        }
        for (DiscussionId const& cand : autopilot_candidates) {
          if (maybe_run_autopilot_step(trays, dispatcher, agent, services, cand, channels,
                                       browser_pane_view)) {
            any_publish = true;
          }
        }
      }
      if (pending.collision_error.has_value()) {
        std::optional<CommittedLaunchIdentity> const committed_launch =
            read_committed_launch_identity_nonblocking(pending.verified_paths->committed_file);
        PendingAgentLaunch failed = std::move(pending);
        erase_current();
        cleanup_verified_launch_files(*failed.verified_paths);
        if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF) {
          agent.revoked_handoff_launch_ids.insert(failed.launched_session_id->value());
        }
        if (committed_launch.has_value()) {
          static_cast<void>(terminate_committed_verified_launch(trays, agent, failed.tray_key,
                                                                failed.pane_id, *committed_launch,
                                                                ARCHIVE_STOP_GRACE_PERIOD));
        }
        rollback_unverified_launch_session(agent, *failed.launched_session_id,
                                           failed.owned_prompt_file, /*allow_identified=*/true);
        services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
        reload_agent_overlay_if_open(agent, services);
        std::string const err =
            failed.collision_error.value_or("Provider session ID collision; handoff aborted.");
        if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
            failed.handoff.has_value()) {
          fail_discussion_handoff_launch(trays, dispatcher, agent, services, *failed.handoff, err,
                                         channels);
        } else {
          agent.runtime.set_status_notice(err);
          any_publish = true;
        }
        continue;
      }
      if (launch_status == "ok" && committed_exists) {
        std::optional<CommittedLaunchIdentity> const committed_launch =
            read_committed_launch_identity_nonblocking(pending.verified_paths->committed_file);
        PendingAgentLaunch completed = std::move(pending);
        erase_current();
        cleanup_verified_launch_files(*completed.verified_paths);
        if (committed_launch.has_value()) {
          agent.confirmed_verified_launches[completed.launched_session_id->value()] =
              *committed_launch;
          agent.confirmed_verified_launches_by_pane[{completed.tray_key, completed.pane_id}] =
              TrackedVerifiedLaunch{
                  .session_id = completed.launched_session_id->value(),
                  .identity = *committed_launch,
              };
        }
        if (completed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
            completed.handoff.has_value()) {
          finalize_discussion_handoff_launch(trays, dispatcher, agent, services, *completed.handoff,
                                             completed.tray_key, completed.pane_id,
                                             *completed.launched_session_id, channels,
                                             browser_pane_view, std::nullopt, committed_launch);
        } else {
          if (completed.success_notice.has_value()) {
            agent.runtime.set_status_notice(*completed.success_notice);
          }
          record_completed_agent_ledger_dispatch(
              agent, services, completed.ledger_dispatch_mode, completed.provenance.ledger_item_id,
              completed.provider, completed.tray_key, *completed.launched_session_id, channels);
          services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
          reload_agent_overlay_if_open(agent, services);
          any_publish = true;
          any_redraw = completed.focus_on_complete || agent.overlay != nullptr;
        }
        continue;
      }
      if (!launch_status.empty()) {
        PendingAgentLaunch failed = std::move(pending);
        erase_current();
        std::string const err =
            launch_status == "ok"
                ? "Launch reported ok without Phase 2 commit marker; aborted."
                : format_verified_launch_error(launch_status, failed.verified_paths->directory);
        cleanup_verified_launch_files(*failed.verified_paths);
        if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF) {
          agent.revoked_handoff_launch_ids.insert(failed.launched_session_id->value());
        }
        rollback_unverified_launch_session(agent, *failed.launched_session_id,
                                           failed.owned_prompt_file, /*allow_identified=*/true);
        services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
        reload_agent_overlay_if_open(agent, services);
        if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
            failed.handoff.has_value()) {
          fail_discussion_handoff_launch(trays, dispatcher, agent, services, *failed.handoff, err,
                                         channels);
        } else {
          agent.runtime.set_status_notice(err);
          any_publish = true;
        }
        continue;
      }

      if (now < pending.deadline) {
        ++index;
        continue;
      }

      if (pending.phase == PendingAgentLaunchPhase::WAITING_FOR_VERIFIED_LAUNCH) {
        // Phase 1 revoke: try unlinking ticket_file before helper claims it.
        bool revoked = ::unlink(pending.verified_paths->ticket_file.c_str()) == 0;
        if (!revoked && errno == ENOENT) {
          // Helper passed Phase 1; try Phase 2 revoke by atomically unlinking claimed_file BEFORE
          // helper can win rename(claimed, committed).
          revoked = ::unlink(pending.verified_paths->claimed_file.c_str()) == 0;
        }
        if (revoked) {
          PendingAgentLaunch failed = std::move(pending);
          erase_current();
          std::string const err =
              format_verified_launch_error("", failed.verified_paths->directory);
          cleanup_verified_launch_files(*failed.verified_paths);
          if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF) {
            agent.revoked_handoff_launch_ids.insert(failed.launched_session_id->value());
          }
          rollback_unverified_launch_session(agent, *failed.launched_session_id,
                                             failed.owned_prompt_file, /*allow_identified=*/true);
          services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
          reload_agent_overlay_if_open(agent, services);
          if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
              failed.handoff.has_value()) {
            fail_discussion_handoff_launch(trays, dispatcher, agent, services, *failed.handoff, err,
                                           channels);
          } else {
            agent.runtime.set_status_notice(err);
            any_publish = true;
          }
          continue;
        }
        // Helper already won Phase 2 rename(claimed, committed) — wait briefly for its pre-opened
        // watcher to report final "ok" or "exec_fail:...".
        pending.phase = PendingAgentLaunchPhase::WAITING_FOR_COMMITTED_STATUS;
        pending.deadline = now + std::chrono::milliseconds(2000);
        ++index;
        continue;
      }

      // R5-H2 + R6-H8 + R12-H4: WAITING_FOR_COMMITTED_STATUS expired without a confirmed "ok"
      // status — NEVER emit a false-positive successful handoff or bind an unconfirmed implementer!
      // Terminate ONLY our verified supervisor/PGID identity (which cleanly sweeps its entire
      // subreaper descendant tree including PGID-changing wrappers like `timeout`, while never
      // signaling any unrelated subsequent foreground command), and force-discard the provisional
      // registration even if a provider hook already attached a provider session ID.
      std::optional<CommittedLaunchIdentity> const committed_launch =
          read_committed_launch_identity_nonblocking(pending.verified_paths->committed_file);
      PendingAgentLaunch unconfirmed = std::move(pending);
      erase_current();
      cleanup_verified_launch_files(*unconfirmed.verified_paths);
      if (unconfirmed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF) {
        agent.revoked_handoff_launch_ids.insert(unconfirmed.launched_session_id->value());
      }
      if (committed_launch.has_value()) {
        static_cast<void>(terminate_committed_verified_launch(
            trays, agent, unconfirmed.tray_key, unconfirmed.pane_id, *committed_launch,
            ARCHIVE_STOP_GRACE_PERIOD));
      }
      rollback_unverified_launch_session(agent, *unconfirmed.launched_session_id,
                                         unconfirmed.owned_prompt_file, /*allow_identified=*/true);
      services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
      reload_agent_overlay_if_open(agent, services);
      if (unconfirmed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
          unconfirmed.handoff.has_value()) {
        fail_discussion_handoff_launch(
            trays, dispatcher, agent, services, *unconfirmed.handoff,
            "Implementer launch was not confirmed by a recognized provider hook; handoff aborted.",
            channels);
      } else {
        agent.runtime.set_status_notice(
            "Agent launch was not confirmed by a recognized provider hook; launch aborted");
        any_publish = true;
      }
    } catch (std::exception const& error) {
      // R10-H4 defense-in-depth: never let any deferred launch/resume/handoff error unwind out of
      // the parent event loop!
      if (!erased_current && index < agent.pending_launches.size()) {
        PendingAgentLaunch failed = std::move(agent.pending_launches[index]);
        erase_current();
        if (failed.verified_paths.has_value()) {
          cleanup_verified_launch_files(*failed.verified_paths);
        }
        if (failed.launched_session_id.has_value()) {
          if (failed.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF) {
            agent.revoked_handoff_launch_ids.insert(failed.launched_session_id->value());
          }
          rollback_unverified_launch_session(agent, *failed.launched_session_id,
                                             failed.owned_prompt_file, /*allow_identified=*/true);
        } else {
          cleanup_owned_prompt_file(failed.owned_prompt_file);
        }
      }
      agent.runtime.set_status_notice(std::string("Deferred launch error: ") + error.what());
      any_publish = true;
    }
  }

  if (any_publish) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (any_redraw) {
    redraw_active_surface(trays, agent, services, browser_pane_view);
  }
  return any_changed;
}

bool pane_owned_by_live_agent_session(AgentContext const& agent, TrayManager const& trays,
                                      std::string_view const tray_key, PaneId const pane_id,
                                      AgentSessionId const& expected_id) {
  if (!trays.has_pane(tray_key, pane_id)) {
    return false;
  }
  if (has_pending_verified_launch_for_pane(agent, tray_key, pane_id)) {
    return false;
  }
  if (!trays.pane_has_foreground_process(tray_key, pane_id)) {
    return false;
  }
  AgentSession const* const owner = agent.runtime.find_active_for_pane(tray_key, pane_id);
  if (owner == nullptr || owner->id != expected_id) {
    return false;
  }
  return owner->state != AgentSessionState::CLOSED && owner->state != AgentSessionState::ARCHIVED &&
         !is_interrupted_session(*owner);
}

bool drain_agent_provider_events(TrayManager const& trays, AgentContext& agent,
                                 WorkspaceServices& services,
                                 std::optional<base::FileDescriptor> const view_descriptor,
                                 std::vector<DiscussionId>* const autopilot_candidates) {
  bool any_state_changed = false;
  AgentSessionTimestamp const event_now = current_agent_timestamp();
  auto reject_handoff_collision = [&agent, &services](AgentSessionId const& launch_id) {
    if (services.discussion.manager.has_bound_implementer_session(launch_id)) {
      return true;
    }
    return std::ranges::any_of(agent.pending_launches, [&launch_id](PendingAgentLaunch const& p) {
      return p.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
             p.launched_session_id == launch_id;
    });
  };
  constexpr std::size_t MAX_DRAIN_PASSES = 16U;
  for (std::size_t pass = 0U; pass < MAX_DRAIN_PASSES; ++pass) {
    std::vector<std::string> const messages = agent.event_channel->read_messages();
    if (messages.empty()) {
      break;
    }
    for (std::string const& message : messages) {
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
              .reject_provider_session_collision = reject_handoff_collision,
              .is_revoked_launch =
                  [&agent](AgentSessionId const& launch_id) {
                    return agent.revoked_handoff_launch_ids.contains(launch_id.value());
                  },
          });
      if (routed.provider_session_collision && routed.colliding_launch_id.has_value()) {
        std::string const existing_label = routed.existing_session_id.has_value()
                                               ? routed.existing_session_id->value()
                                               : std::string("another session");
        for (PendingAgentLaunch& pending : agent.pending_launches) {
          if (pending.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
              pending.launched_session_id == *routed.colliding_launch_id &&
              !pending.collision_error.has_value()) {
            pending.collision_error =
                "Implementer reported provider session ID already registered to " + existing_label +
                "; handoff aborted.";
            agent.revoked_handoff_launch_ids.insert(routed.colliding_launch_id->value());
            any_state_changed = true;
          }
        }
      }
      if (routed.turn_finished && routed.session_id.has_value()) {
        if (std::optional<DiscussionId> const updated_disc =
                services.discussion.manager.handle_implementer_stop_hook(
                    *routed.session_id, DiscussionTimestamp(event_now.milliseconds_since_epoch()));
            updated_disc.has_value()) {
          services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
          if (services.discussion.manager.open_discussion_id() == updated_disc) {
            if (Discussion const* const detail = services.discussion.manager.find(*updated_disc);
                detail != nullptr) {
              send_discussion_detail_event(
                  view_descriptor, *detail, services.discussion.queue, agent.runtime,
                  services.discussion.manager.live_progress(*updated_disc));
            }
          }
          any_state_changed = true;
        }
        if (autopilot_candidates != nullptr) {
          if (std::optional<DiscussionId> const bound_disc =
                  services.discussion.manager.find_discussion_by_bound_implementer(
                      *routed.session_id);
              bound_disc.has_value() && std::ranges::find(*autopilot_candidates, *bound_disc) ==
                                            autopilot_candidates->end()) {
            autopilot_candidates->push_back(*bound_disc);
          }
        }
      }
      any_state_changed = routed.state_changed || any_state_changed;
    }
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
  static_cast<void>(view_descriptor);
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

    std::string const active_tray_key = trays.active_id().key();
    PaneId dest_pane = trays.active_focused_pane_id();
    if (!trays.pane_is_prompt_ready(active_tray_key, dest_pane) &&
        trays.pane_prompt_generation(active_tray_key, dest_pane) == 0U) {
      agent.pending_launches.push_back(PendingAgentLaunch{
          .kind = PendingAgentLaunchKind::RESUME_AGENT,
          .phase = PendingAgentLaunchPhase::WAITING_FOR_PROMPT,
          .tray_key = active_tray_key,
          .pane_id = dest_pane,
          .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000),
          .provenance = {},
          .resume_session_id = session_id,
          .resume_workspace_path = session.location.workspace_path,
          .shell_input = {},
          .editor_command = {},
          .owned_prompt_file = std::nullopt,
      });
      return {.changed = true, .sources_invalidated = sources_invalidated};
    }
    if (!pane_available_for_resume(trays, agent, active_tray_key, dest_pane, session_id) ||
        pane_has_pending_launch(agent, active_tray_key, dest_pane)) {
      PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, dest_pane);
      PaneId const new_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
      sources_invalidated = true;
      agent.pending_launches.push_back(PendingAgentLaunch{
          .kind = PendingAgentLaunchKind::RESUME_AGENT,
          .phase = PendingAgentLaunchPhase::WAITING_FOR_PROMPT,
          .tray_key = active_tray_key,
          .pane_id = new_pane,
          .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000),
          .provenance = {},
          .resume_session_id = session_id,
          .resume_workspace_path = session.location.workspace_path,
          .shell_input = {},
          .editor_command = {},
          .owned_prompt_file = std::nullopt,
      });
      return {.changed = true, .sources_invalidated = sources_invalidated};
    }
    target = resolve_pane_location(trays, services, active_tray_key, dest_pane);
  }

  if (!target.has_value()) {
    agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                      "Resume failed: unable to locate destination pane");
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  if (!session.location.workspace_path.empty()) {
    target->workspace_path = session.location.workspace_path;
  }

  bool launched_in_pane = false;
  try {
    AgentResumePlan const plan =
        agent.runtime.prepare_resume(session_id, *target, *agent.event_channel);
    if (plan.error.has_value()) {
      return {.changed = true, .sources_invalidated = sources_invalidated};
    }
    std::vector<std::string> const exec_command =
        wrap_command_in_directory_if_needed(trays, *target, plan.command);
    if (!trays.launch_command_in_pane(target->tray_key, target->pane_id, exec_command)) {
      agent.runtime.mark_resume_failure(session_id,
                                        AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                        "Resume failed: destination pane is busy");
      return {.changed = true, .sources_invalidated = sources_invalidated};
    }
    launched_in_pane = true;
  } catch (std::exception const& error) {
    agent.runtime.mark_resume_failure(session_id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                      std::string("Resume failed: ") + error.what());
    return {.changed = true, .sources_invalidated = sources_invalidated};
  }
  if (launched_in_pane) {
    try {
      static_cast<void>(agent.runtime.commit_resume(session_id, *target, now));
    } catch (std::exception const& error) {
      agent.runtime.set_status_notice(
          std::string("Agent resumed, but failed to persist session state: ") + error.what());
    }
  }
  return {.changed = true, .sources_invalidated = sources_invalidated};
}

bool terminate_committed_verified_launch(TrayManager const& trays, AgentContext& agent,
                                         std::string_view const tray_key, PaneId const pane_id,
                                         CommittedLaunchIdentity const& identity,
                                         std::chrono::milliseconds const grace_period) {
  bool const supervisor_matches = supervisor_identity_still_matches(identity);
  std::optional<base::ProcessId> const current_fg =
      trays.pane_foreground_process_group(tray_key, pane_id);
  bool const fg_matches = current_fg.has_value() && *current_fg == identity.process_group;
  if (!supervisor_matches && !fg_matches) {
    return false;
  }
  if (supervisor_matches && identity.supervisor_pid.has_value()) {
    static_cast<void>(::kill(identity.supervisor_pid->value(), SIGTERM));
  }
  if (fg_matches) {
    static_cast<void>(::kill(-identity.process_group.value(), SIGTERM));
  }
  agent.pending_kills.push_back(PendingProcessKill{
      .tray_key = std::string(tray_key),
      .pane_id = pane_id,
      .process_group = identity.process_group,
      .escalate_at = std::chrono::steady_clock::now() + grace_period,
      .supervisor_pid = supervisor_matches ? identity.supervisor_pid : std::nullopt,
      .supervisor_starttime = supervisor_matches ? identity.supervisor_starttime : std::nullopt,
  });
  return true;
}

void retire_confirmed_verified_launch_for_pane(TrayManager const& trays, AgentContext& agent,
                                               std::string_view const tray_key,
                                               PaneId const pane_id) {
  auto const pane_it =
      agent.confirmed_verified_launches_by_pane.find({std::string(tray_key), pane_id});
  if (pane_it == agent.confirmed_verified_launches_by_pane.end()) {
    return;
  }
  std::optional<base::ProcessId> const current_fg =
      trays.pane_foreground_process_group(tray_key, pane_id);
  bool const still_live =
      supervisor_identity_still_matches(pane_it->second.identity) ||
      (current_fg.has_value() && *current_fg == pane_it->second.identity.process_group);
  if (!still_live) {
    agent.confirmed_verified_launches.erase(pane_it->second.session_id);
    agent.confirmed_verified_launches_by_pane.erase(pane_it);
  }
}

void process_pending_kills(TrayManager const& trays, AgentContext& agent) {
  if (agent.pending_kills.empty()) {
    return;
  }
  auto const now = std::chrono::steady_clock::now();
  std::vector<PendingProcessKill> remaining;
  remaining.reserve(agent.pending_kills.size());
  for (PendingProcessKill& pending : agent.pending_kills) {
    CommittedLaunchIdentity const identity{
        .process_group = pending.process_group,
        .supervisor_pid = pending.supervisor_pid,
        .supervisor_starttime = pending.supervisor_starttime,
    };
    bool const supervisor_matches = supervisor_identity_still_matches(identity);
    std::optional<base::ProcessId> const current_pgid =
        trays.pane_foreground_process_group(pending.tray_key, pending.pane_id);
    bool const fg_matches = current_pgid.has_value() && *current_pgid == pending.process_group;
    if (!supervisor_matches && !fg_matches) {
      continue;
    }
    if (now >= pending.escalate_at) {
      if (supervisor_matches && pending.supervisor_pid.has_value()) {
        static_cast<void>(::kill(pending.supervisor_pid->value(), SIGKILL));
      }
      if (fg_matches) {
        static_cast<void>(::kill(-pending.process_group.value(), SIGKILL));
      }
      continue;
    }
    remaining.push_back(std::move(pending));
  }
  agent.pending_kills = std::move(remaining);
}

bool process_pending_delayed_writes(TrayManager& trays, AgentContext& agent,
                                    DiscussionContext* const discussion,
                                    std::optional<base::FileDescriptor> const view_descriptor) {
  if (agent.pending_delayed_writes.empty()) {
    return false;
  }
  auto const now = std::chrono::steady_clock::now();
  bool state_changed = false;
  std::vector<PendingDelayedWrite> remaining;
  remaining.reserve(agent.pending_delayed_writes.size());
  for (PendingDelayedWrite& pending : agent.pending_delayed_writes) {
    if (now < pending.send_at) {
      remaining.push_back(std::move(pending));
      continue;
    }
    if (pending.expected_agent_session_id.has_value() &&
        !pane_owned_by_live_agent_session(agent, trays, pending.tray_key, pending.pane_id,
                                          *pending.expected_agent_session_id)) {
      if (pending.review_delivery_guard.has_value()) {
        mark_review_delivery_aborted(
            agent, discussion, *pending.review_delivery_guard,
            "Bound implementer pane exited before review findings delivery completed -- inspect "
            "pane or recheck.",
            view_descriptor, state_changed);
      }
      continue;
    }
    if (pending.review_delivery_guard.has_value() &&
        !revalidate_review_delivery_guard(agent, discussion, *pending.review_delivery_guard,
                                          view_descriptor, state_changed)) {
      continue;
    }
    if (trays.write_pane_input(pending.tray_key, pending.pane_id, pending.bytes)) {
      agent.runtime.record_pane_activity(pending.tray_key, pending.pane_id,
                                         current_agent_timestamp());
    }
  }
  agent.pending_delayed_writes = std::move(remaining);
  return state_changed;
}

bool process_pending_pane_pastes(TrayManager& trays, AgentContext& agent,
                                 ClipboardContext& clipboard, DiscussionContext* const discussion,
                                 std::optional<base::FileDescriptor> const view_descriptor) {
  if (agent.pending_pane_pastes.empty()) {
    return false;
  }
  auto const now = std::chrono::steady_clock::now();
  bool any_changed = false;
  std::vector<PendingPanePaste> remaining;
  remaining.reserve(agent.pending_pane_pastes.size());
  std::vector<std::pair<std::string, PaneId>> busy_panes;
  for (PendingPanePaste& paste : agent.pending_pane_pastes) {
    if (paste.expected_agent_session_id.has_value() &&
        !pane_owned_by_live_agent_session(agent, trays, paste.tray_key, paste.pane_id,
                                          *paste.expected_agent_session_id)) {
      if (paste.review_delivery_guard.has_value()) {
        mark_review_delivery_aborted(
            agent, discussion, *paste.review_delivery_guard,
            "Bound implementer pane exited before review findings delivery completed -- inspect "
            "pane or recheck.",
            view_descriptor, any_changed);
      }
      continue;
    }
    if (paste.review_delivery_guard.has_value() &&
        !revalidate_review_delivery_guard(agent, discussion, *paste.review_delivery_guard,
                                          view_descriptor, any_changed)) {
      continue;
    }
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
        if (paste.review_delivery_guard.has_value()) {
          mark_review_delivery_aborted(
              agent, discussion, *paste.review_delivery_guard,
              "Target implementer pane failed during review findings delivery -- inspect pane or "
              "recheck.",
              view_descriptor, any_changed);
        }
        continue;
      }
      if (*written > 0U) {
        paste.offset += *written;
        paste.last_progress_at = now;
      } else if ((now - paste.last_progress_at) >= PASTE_STALL_TIMEOUT) {
        any_changed = true;
        clipboard.manager.set_notice("Paste timed out: pane stopped reading input");
        if (paste.review_delivery_guard.has_value()) {
          mark_review_delivery_aborted(
              agent, discussion, *paste.review_delivery_guard,
              "Review findings delivery timed out while writing to implementer pane.",
              view_descriptor, any_changed);
        }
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
          .expected_agent_session_id = std::move(paste.expected_agent_session_id),
          .review_delivery_guard = std::move(paste.review_delivery_guard),
      });
    }
  }
  agent.pending_pane_pastes = std::move(remaining);
  return any_changed;
}

bool enqueue_pane_paste(TrayManager& trays, AgentContext& agent, ClipboardContext& clipboard,
                        PanePasteRequest const& request, DiscussionContext* const discussion,
                        std::optional<base::FileDescriptor> const view_descriptor) {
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
      .expected_agent_session_id = request.expected_agent_session_id,
      .review_delivery_guard = request.review_delivery_guard,
  });
  static_cast<void>(
      process_pending_pane_pastes(trays, agent, clipboard, discussion, view_descriptor));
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
      services.discussion.queue.build_unified_picker_rows(
          agent.runtime, services.discussion.manager, AgentPickerView::RECENT,
          current_agent_timestamp().milliseconds_since_epoch()),
      size, std::nullopt, std::string("Send Quote to Agent or Discussion"));
}

AgentLaunchResult launch_agent_in_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices const& services, std::string_view const target_tray_key,
    AgentProvider const provider, std::optional<std::string> initial_prompt,
    ParentChannels const channels, AgentLaunchProvenance provenance,
    std::optional<std::filesystem::path> working_directory_override,
    std::optional<PendingDiscussionHandoffInfo> handoff,
    std::optional<LedgerDispatchMode> ledger_dispatch_mode,
    std::optional<std::string> success_notice, bool const focus_on_complete) {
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
  PaneId target_pane = *maybe_target_pane;
  bool const stopping_archived_foreground =
      std::ranges::any_of(agent.pending_kills, [&](PendingProcessKill const& pending) {
        return pending.tray_key == target_tray_key && pending.pane_id == target_pane;
      });
  bool const pane_has_queued_launch = pane_has_pending_launch(agent, target_tray_key, target_pane);
  bool did_split = false;
  if (pane_has_queued_launch || (!stopping_archived_foreground &&
                                 trays.pane_prompt_generation(target_tray_key, target_pane) > 0U &&
                                 trays.pane_has_foreground_process(target_tray_key, target_pane))) {
    PaneSplitAxis const axis = auto_split_axis_for_pane(trays, target_tray_key, target_pane);
    std::optional<PaneId> const split_pane =
        trays.split_tray_focused_pane(target_tray_key, axis, PaneInsertion::AFTER);
    if (!split_pane.has_value()) {
      result.error = "Unable to split pane in target tray";
      return result;
    }
    target_pane = *split_pane;
    did_split = true;
    result.sources_invalidated = true;
    result.redraw = target_tray_key == trays.active_id().key();
  }
  result.pane_id = target_pane;

  bool const should_wait_for_prompt =
      !trays.pane_is_prompt_ready(target_tray_key, target_pane) &&
      (did_split || stopping_archived_foreground ||
       trays.pane_prompt_generation(target_tray_key, target_pane) == 0U);
  if (should_wait_for_prompt) {
    agent.pending_launches.push_back(PendingAgentLaunch{
        .kind = handoff.has_value() ? PendingAgentLaunchKind::DISCUSSION_HANDOFF
                                    : PendingAgentLaunchKind::NEW_AGENT,
        .phase = PendingAgentLaunchPhase::WAITING_FOR_PROMPT,
        .tray_key = std::string(target_tray_key),
        .pane_id = target_pane,
        .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000),
        .provider = provider,
        .initial_prompt = std::move(initial_prompt),
        .provenance = std::move(provenance),
        .working_directory_override = std::move(working_directory_override),
        .ledger_dispatch_mode = ledger_dispatch_mode,
        .success_notice = std::move(success_notice),
        .focus_on_complete = focus_on_complete,
        .resume_workspace_path = {},
        .shell_input = {},
        .editor_command = {},
        .handoff = std::move(handoff),
        .owned_prompt_file = std::nullopt,
    });
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
    result.pending = true;
    return result;
  }

  PreparedPaneLaunchOutcome dispatched = dispatch_agent_on_ready_pane(
      trays, agent, services, target_tray_key, target_pane, provider, std::move(initial_prompt),
      provenance, working_directory_override);
  if (dispatched.waiting_verified && dispatched.session_id.has_value() &&
      dispatched.verified_paths.has_value()) {
    agent.pending_launches.push_back(PendingAgentLaunch{
        .kind = handoff.has_value() ? PendingAgentLaunchKind::DISCUSSION_HANDOFF
                                    : PendingAgentLaunchKind::NEW_AGENT,
        .phase = PendingAgentLaunchPhase::WAITING_FOR_VERIFIED_LAUNCH,
        .tray_key = std::string(target_tray_key),
        .pane_id = target_pane,
        .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000),
        .provider = provider,
        .provenance = std::move(provenance),
        .working_directory_override = std::move(working_directory_override),
        .ledger_dispatch_mode = ledger_dispatch_mode,
        .success_notice = std::move(success_notice),
        .focus_on_complete = focus_on_complete,
        .resume_workspace_path = {},
        .shell_input = {},
        .editor_command = {},
        .handoff = std::move(handoff),
        .launched_session_id = dispatched.session_id,
        .owned_prompt_file = std::move(dispatched.owned_prompt_file),
        .verified_paths = std::move(dispatched.verified_paths),
    });
    result.pending = true;
    return result;
  }
  if (dispatched.launched && dispatched.session_id.has_value()) {
    result.launched = true;
    result.session_id = *dispatched.session_id;
    result.pane_id = target_pane;
  } else {
    result.error = std::move(dispatched.error);
  }
  return result;
}

AgentLaunchResult launch_agent_in_active_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices const& services, AgentProvider const provider,
    std::optional<std::string> initial_prompt, ParentChannels const channels,
    AgentLaunchProvenance provenance,
    std::optional<LedgerDispatchMode> const ledger_dispatch_mode) {
  return launch_agent_in_tray(trays, dispatcher, agent, services, trays.active_id().key(), provider,
                              std::move(initial_prompt), channels, std::move(provenance),
                              std::nullopt, std::nullopt, ledger_dispatch_mode);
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

namespace {

// R7-H7: When archiving a provisional agent session whose verified launch is still pending,
// inspect the committed PGID BEFORE revoking/unlinking launch files, fail any associated handoff,
// and ONLY signal -committed_pgid when the pane's current foreground PGID still matches (never
// blindly closing the pane or killing an unrelated foreground command).
bool cancel_pending_launch_on_archive(TrayManager& trays, ParentCommandDispatcher const& dispatcher,
                                      AgentContext& agent, WorkspaceServices& services,
                                      AgentSessionId const& session_id,
                                      ParentChannels const channels) {
  auto const it = std::ranges::find_if(agent.pending_launches, [&](PendingAgentLaunch const& p) {
    return p.launched_session_id.has_value() && *p.launched_session_id == session_id;
  });
  if (it == agent.pending_launches.end()) {
    return false;
  }
  PendingAgentLaunch cancelled = std::move(*it);
  agent.pending_launches.erase(it);

  std::optional<CommittedLaunchIdentity> committed_launch;
  if (cancelled.verified_paths.has_value()) {
    // Revoke ticket/claimed first if not yet committed, then read committed identity before
    // cleanup.
    static_cast<void>(::unlink(cancelled.verified_paths->ticket_file.c_str()));
    static_cast<void>(::unlink(cancelled.verified_paths->claimed_file.c_str()));
    committed_launch =
        read_committed_launch_identity_nonblocking(cancelled.verified_paths->committed_file);
    cleanup_verified_launch_files(*cancelled.verified_paths);
  }
  // R9-H5: Clean up ONLY the explicitly owned private prompt file created by MOE for this launch.
  cleanup_owned_prompt_file(cancelled.owned_prompt_file);
  if (cancelled.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF) {
    agent.revoked_handoff_launch_ids.insert(session_id.value());
  }
  if (committed_launch.has_value()) {
    static_cast<void>(terminate_committed_verified_launch(trays, agent, cancelled.tray_key,
                                                          cancelled.pane_id, *committed_launch,
                                                          ARCHIVE_STOP_GRACE_PERIOD));
  }
  if (cancelled.kind == PendingAgentLaunchKind::DISCUSSION_HANDOFF &&
      cancelled.handoff.has_value()) {
    fail_discussion_handoff_launch(trays, dispatcher, agent, services, *cancelled.handoff,
                                   "Implementer session was archived before launch completed.",
                                   channels);
  }
  return true;
}

}  // namespace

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
  // R8-M5: Destination-sensitive input actions (injectPrompt, sendInput) require a valid explicit
  // sessionId and MUST NEVER fall back to an implicitly highlighted picker row.
  auto resolve_explicit_session_id = [&]() -> std::optional<AgentSessionId> {
    if (is_valid_agent_identifier(action.session_id)) {
      return AgentSessionId(action.session_id);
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
    if (!action.initial_prompt.empty()) {
      std::optional<AgentSessionId> const id = resolve_explicit_session_id();
      if (!id.has_value()) {
        services.discussion.manager.clear_status_notice();
        agent.runtime.set_status_notice("Cannot send prompt: explicit sessionId is required");
        publish = true;
      } else if (AgentSession const* const existing = agent.runtime.find(*id);
                 existing != nullptr) {
        AgentSession const session = *existing;
        if (pane_owned_by_live_agent_session(agent, trays, session.location.tray_key,
                                             session.location.pane_id, session.id)) {
          static_cast<void>(
              trays.focus_tray_pane(session.location.tray_key, session.location.pane_id));
          if (enqueue_pane_paste(trays, agent, clipboard,
                                 PanePasteRequest{
                                     .tray_key = session.location.tray_key,
                                     .pane_id = session.location.pane_id,
                                     .text = action.initial_prompt,
                                     .submit_enter_after = action.submit,
                                     .expected_agent_session_id = session.id,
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
          services.discussion.manager.clear_status_notice();
          agent.runtime.set_status_notice(
              "Cannot send prompt: agent session is closed or no longer active on that pane");
          publish = true;
        }
      }
    }
  } else if (kind == "sendInput") {
    // R7-H1 + R8-M5: Agent-directed raw input (keys, Enter, Tab, touch scroll) requires an
    // explicit valid sessionId (no picker fallback) and enforces live-ownership + foreground
    // checks.
    if (!action.initial_prompt.empty()) {
      std::optional<AgentSessionId> const id = resolve_explicit_session_id();
      if (!id.has_value()) {
        services.discussion.manager.clear_status_notice();
        agent.runtime.set_status_notice("Cannot send input: explicit sessionId is required");
        publish = true;
      } else if (AgentSession const* const existing = agent.runtime.find(*id);
                 existing != nullptr) {
        AgentSession const session = *existing;
        if (pane_owned_by_live_agent_session(agent, trays, session.location.tray_key,
                                             session.location.pane_id, session.id)) {
          if (trays.write_pane_input(session.location.tray_key, session.location.pane_id,
                                     action.initial_prompt)) {
            agent.runtime.record_pane_activity(session.location.tray_key, session.location.pane_id,
                                               now);
          }
        } else {
          services.discussion.manager.clear_status_notice();
          agent.runtime.set_status_notice(
              "Cannot send input: agent session is closed or no longer active on that pane");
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
          ++services.user_navigation_epoch;
          FocusOrResumeResult const focused =
              focus_or_resume_session(pane_target->session_id, trays, agent, services,
                                      channels.view, open_disc.has_value());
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
            std::optional<LedgerDispatchMode> dispatch_mode;
            if (!action.ledger_item_id.empty()) {
              provenance.ledger_item_id = action.ledger_item_id;
              provenance.spawned_by = "Ledger " + action.ledger_item_id;
              if (is_valid_ledger_item_id(action.ledger_item_id)) {
                dispatch_mode = LedgerDispatchMode::SINGLE_AGENT;
              }
            }
            AgentLaunchResult const launched = launch_agent_in_active_tray(
                trays, dispatcher, agent, services, *provider, std::move(prompt), channels,
                std::move(provenance), dispatch_mode);
            sources_invalidated = launched.sources_invalidated || sources_invalidated;
            redraw = launched.redraw || redraw;
            if (launched.launched && launched.session_id.has_value() && dispatch_mode.has_value()) {
              record_completed_agent_ledger_dispatch(
                  agent, services, dispatch_mode, std::optional<std::string>(action.ledger_item_id),
                  *provider, launched.tray_key, *launched.session_id, channels);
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
        if (trays.pane_is_prompt_ready(active_tray_key, target_pane)) {
          static_cast<void>(
              trays.write_pane_input(active_tray_key, target_pane, action.initial_prompt + "\r"));
        } else {
          enqueue_pending_shell_command(agent, active_tray_key, target_pane, action.initial_prompt);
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
          ++services.user_navigation_epoch;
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
      ++services.user_navigation_epoch;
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
      FocusOrResumeResult const focused =
          focus_or_resume_session(*id, trays, agent, services, channels.view, had_open_disc);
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
        bool const handled_pending_launch =
            cancel_pending_launch_on_archive(trays, dispatcher, agent, services, *id, channels);
        if (!handled_pending_launch && location.has_value()) {
          ArchivePaneTeardownResult const teardown =
              close_or_stop_archived_session_pane(trays, agent, *location, id);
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
          invalidate_pending_handoffs_for_discussion(
              trays, dispatcher, agent, services, DiscussionId(*disc_id),
              "Discussion was archived before pending handoff launched.", channels);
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
      if (!is_valid_agent_identifier(action.session_id) || action.confirmation_generation == 0U) {
        agent.runtime.set_status_notice(
            "Archive confirmation requires matching agent target and generation.");
        publish = true;
      } else {
        AgentArchiveConfirmationInput const confirm_input{
            .confirmed = action.confirmed,
            .expected_id = AgentSessionId(action.session_id),
            .expected_generation = action.confirmation_generation,
        };
        AgentArchiveResolution const resolved =
            agent.runtime.resolve_archive_confirmation(confirm_input, now);
        if (resolved.rejected) {
          agent.runtime.set_status_notice("Archive confirmation ignored: pending agent changed.");
        } else if (resolved.archived) {
          bool const handled_pending_launch = cancel_pending_launch_on_archive(
              trays, dispatcher, agent, services, AgentSessionId(action.session_id), channels);
          if (!handled_pending_launch && resolved.location_to_interrupt.has_value()) {
            ArchivePaneTeardownResult const teardown = close_or_stop_archived_session_pane(
                trays, agent, *resolved.location_to_interrupt, AgentSessionId(action.session_id));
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
      services.discussion.manager.set_open_discussion(std::nullopt);
      ++services.user_navigation_epoch;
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
      std::string const cleared_key = tray_id->key();
      static_cast<void>(reconcile_closed_or_missing_panes(trays, agent, services, cleared_key));
      invalidate_pending_handoffs_for_inactive_discussions(trays, dispatcher, agent, services,
                                                           channels);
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
        invalidate_pending_handoffs_for_inactive_discussions(trays, dispatcher, agent, services,
                                                             channels);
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
        reload_agent_overlay_if_open(agent, services);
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
        std::optional<std::string> bg_notice;
        if (!focus_on_complete) {
          std::string notice = "Spawned " +
                               std::string(agent_provider_display_name(*launch_provider)) + " in " +
                               format_tray_display_name(opened_tray->id, services);
          if (provenance.spawned_by.has_value()) {
            notice += " (via " + *provenance.spawned_by + ")";
          }
          bg_notice = std::move(notice);
        }
        std::optional<LedgerDispatchMode> const dispatch_mode_opt =
            provenance.ledger_item_id.has_value() ? std::optional<LedgerDispatchMode>(dispatch_mode)
                                                  : std::nullopt;
        AgentLaunchResult const launched = launch_agent_in_tray(
            trays, dispatcher, agent, services, target_tray_key, *launch_provider,
            std::move(prompt), channels, provenance, std::nullopt, std::nullopt, dispatch_mode_opt,
            bg_notice, focus_on_complete);
        if (launched.launched && launched.session_id.has_value()) {
          record_completed_agent_ledger_dispatch(agent, services, dispatch_mode_opt,
                                                 provenance.ledger_item_id, *launch_provider,
                                                 target_tray_key, *launched.session_id, channels);
          if (bg_notice.has_value()) {
            agent.runtime.set_status_notice(*bg_notice);
          }
        }
      } else if (launch_shell) {
        if (!initial_prompt.empty()) {
          if (std::optional<PaneId> const target_pane = trays.tray_focused_pane_id(target_tray_key);
              target_pane.has_value()) {
            if (trays.pane_is_prompt_ready(target_tray_key, *target_pane)) {
              static_cast<void>(
                  trays.write_pane_input(target_tray_key, *target_pane, initial_prompt + "\r"));
            } else {
              enqueue_pending_shell_command(agent, target_tray_key, *target_pane, initial_prompt);
            }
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
