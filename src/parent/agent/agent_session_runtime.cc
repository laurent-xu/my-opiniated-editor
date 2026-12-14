#include "src/parent/agent/agent_session_runtime.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace moe::parent {
namespace {

std::vector<std::string> parse_command_override(char const* const env_name,
                                                std::vector<std::string> fallback) {
  char const* const raw = std::getenv(env_name);
  if (raw == nullptr || raw[0] == '\0') {
    return fallback;
  }
  std::vector<std::string> parts;
  std::string_view remaining(raw);
  while (!remaining.empty()) {
    while (!remaining.empty() && remaining.front() == ' ') {
      remaining.remove_prefix(1U);
    }
    if (remaining.empty()) {
      break;
    }
    std::size_t const space = remaining.find(' ');
    if (space == std::string_view::npos) {
      parts.emplace_back(remaining);
      break;
    }
    parts.emplace_back(remaining.substr(0U, space));
    remaining.remove_prefix(space + 1U);
  }
  return parts.empty() ? std::move(fallback) : std::move(parts);
}

std::uint64_t next_sequence_from_registry(AgentSessionRegistry const& registry) {
  std::uint64_t highest = 0U;
  constexpr std::string_view PREFIX = "agent-";
  for (AgentSession const& session : registry.snapshot().sessions) {
    std::string_view const id = session.id.value();
    if (!id.starts_with(PREFIX)) {
      continue;
    }
    std::string_view const suffix = id.substr(PREFIX.size());
    std::uint64_t value = 0U;
    auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
    if (ec == std::errc{} && ptr == suffix.data() + suffix.size()) {
      highest = std::max(highest, value);
    }
  }
  return highest + 1U;
}

bool program_status_matches_provider(AgentProvider const provider,
                                     std::optional<std::string> const& app) noexcept {
  if (!app.has_value()) {
    return true;
  }
  switch (provider) {
    case AgentProvider::ANTIGRAVITY:
      return *app == "antigravity" || *app == "agy";
    case AgentProvider::CODEX:
      return *app == "codex";
    case AgentProvider::CLAUDE_CODE:
      return *app == "claude" || *app == "claude-code";
  }
  return false;
}

AgentNeedsActionReason needs_action_reason_for_blocked_kind(
    std::optional<OscBlockedKind> const kind) noexcept {
  if (!kind.has_value()) {
    return AgentNeedsActionReason::STRUCTURED_INPUT;
  }
  switch (*kind) {
    case OscBlockedKind::PERMISSION:
      return AgentNeedsActionReason::PERMISSION;
    case OscBlockedKind::AUTH:
      return AgentNeedsActionReason::AUTHENTICATION;
    case OscBlockedKind::QUESTION:
    case OscBlockedKind::OTHER:
      return AgentNeedsActionReason::STRUCTURED_INPUT;
  }
  return AgentNeedsActionReason::STRUCTURED_INPUT;
}

}  // namespace

AgentProviderCommands configured_agent_provider_commands() {
  return AgentProviderCommands{
      .codex = parse_command_override("MOE_CODEX_COMMAND", {"codex"}),
      .claude_code = parse_command_override("MOE_CLAUDE_COMMAND", {"claude"}),
      .antigravity = parse_command_override("MOE_AGY_COMMAND", {"agy"}),
  };
}

std::uint32_t configured_max_agent_spawn_depth() {
  char const* const raw = std::getenv("MOE_MAX_AGENT_SPAWN_DEPTH");
  if (raw == nullptr || raw[0] == '\0') {
    return DEFAULT_MAX_AGENT_SPAWN_DEPTH;
  }
  std::string_view const view(raw);
  std::uint32_t value = 0U;
  auto const [ptr, ec] = std::from_chars(view.data(), view.data() + view.size(), value);
  if (ec != std::errc{} || ptr != view.data() + view.size()) {
    return DEFAULT_MAX_AGENT_SPAWN_DEPTH;
  }
  return std::min(value, HARD_MAX_AGENT_SPAWN_DEPTH);
}

AgentSessionTimestamp current_agent_timestamp() {
  auto const now = std::chrono::system_clock::now().time_since_epoch();
  auto const ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
  return AgentSessionTimestamp(ms);
}

AgentSessionRuntime AgentSessionRuntime::load(std::filesystem::path store_path,
                                              AgentProviderCommands commands,
                                              AgentSessionTimestamp const now) {
  AgentSessionRegistryStore store(std::move(store_path));
  AgentSessionRegistry registry = store.load();
  // Preserve pre-reconciliation monotonic sequence so discarded unidentified launches can never
  // cause historical agent IDs (e.g. discussion implementer bindings) to alias new sessions.
  std::uint64_t const pre_reconcile_next =
      std::max(registry.next_session_sequence(), next_sequence_from_registry(registry));
  registry.advance_next_session_sequence(pre_reconcile_next);
  std::size_t const reconciled = registry.reconcile_after_restart(now);
  std::size_t const expired = registry.archive_idle_sessions(AgentIdleExpiry{
      .cutoff = AgentSessionTimestamp(now.milliseconds_since_epoch() - AGENT_IDLE_EXPIRY_MS),
      .archived_at = now,
  });
  std::uint64_t const next_seq =
      std::max(registry.next_session_sequence(), next_sequence_from_registry(registry));
  registry.advance_next_session_sequence(next_seq);
  AgentSessionRuntime runtime(std::move(store), std::move(registry), std::move(commands), next_seq);
  if (reconciled > 0U || expired > 0U) {
    // R11-H3: Post-load persistence failure MUST NOT throw into load_or_recover()'s corruption
    // recovery handler and discard an otherwise valid, reconciled registry.
    runtime.persist_best_effort("restart_reconciliation");
  }
  return runtime;
}

AgentSessionRuntime AgentSessionRuntime::load_or_recover(std::filesystem::path store_path,
                                                         AgentProviderCommands commands,
                                                         AgentSessionTimestamp const now) {
  try {
    return load(store_path, commands, now);
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: failed to load agent session registry (" << store_path.string()
              << "): " << error.what() << "; starting with an empty queue\n";
    std::error_code rename_error;
    std::filesystem::path backup = store_path;
    backup += ".corrupt";
    std::filesystem::rename(store_path, backup, rename_error);
    AgentSessionRuntime recovered(AgentSessionRegistryStore(std::move(store_path)),
                                  AgentSessionRegistry{}, std::move(commands), 1U);
    recovered.set_status_notice("Recovered from unreadable agent queue state");
    return recovered;
  }
}

AgentSessionRuntime::AgentSessionRuntime(AgentSessionRegistryStore store_value,
                                         AgentSessionRegistry registry_value,
                                         AgentProviderCommands commands_value,
                                         std::uint64_t const next_sequence_value)
    : store(std::move(store_value)),
      registry(std::move(registry_value)),
      provider_commands(std::move(commands_value)),
      next_session_sequence(next_sequence_value) {}

AgentSessionId AgentSessionRuntime::allocate_session_id() {
  std::uint64_t const seq = next_session_sequence++;
  registry.advance_next_session_sequence(next_session_sequence);
  return AgentSessionId("agent-" + std::to_string(seq));
}

void AgentSessionRuntime::persist() { store.save(registry); }

void AgentSessionRuntime::persist_best_effort(std::string_view const context) {
  try {
    persist();
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: failed to persist agent registry (" << context
              << "): " << error.what() << '\n';
    if (!notice.has_value()) {
      set_status_notice(std::string("Failed to persist session state: ") + error.what());
    }
  }
}

AgentLaunchPlan AgentSessionRuntime::prepare_launch(AgentProvider const provider,
                                                    AgentSessionLocation const& location,
                                                    bool const pane_prompt_ready,
                                                    AgentProviderEventChannel const& channel,
                                                    AgentSessionTimestamp const now,
                                                    std::optional<std::string> initial_prompt,
                                                    AgentLaunchProvenance provenance) {
  clear_status_notice();
  if (!pane_prompt_ready) {
    set_status_notice("Pane is busy or shell prompt is not ready");
    return {.session_id = std::nullopt, .command = {}, .error = notice};
  }
  if (AgentSession const* const existing =
          registry.find_active_for_pane(location.tray_key, location.pane_id);
      existing != nullptr && (existing->state == AgentSessionState::WORKING ||
                              existing->state == AgentSessionState::NEEDS_ACTION)) {
    set_status_notice("Pane already has an active agent session");
    return {.session_id = std::nullopt, .command = {}, .error = notice};
  }

  AgentSessionId const session_id = allocate_session_id();
  std::vector<std::string> instrumented;
  std::optional<std::filesystem::path> owned_prompt_file;
  try {
    std::vector<std::string> const base_command = agent_launch_command(provider, provider_commands);
    instrumented = channel.instrument_command(AgentCommandInstrumentation{
        .command = base_command,
        .launch_id = session_id,
        .provider = provider,
        .tray_key = location.tray_key,
        .pane_id = location.pane_id,
        .spawn_depth = provenance.spawn_depth,
        .ledger_item_id = provenance.ledger_item_id,
        .workspace_path = location.workspace_path,
    });
    if (initial_prompt.has_value() && !initial_prompt->empty()) {
      AttachedAgentPromptCommand attached =
          attach_agent_initial_prompt(std::move(instrumented), provider, *initial_prompt);
      instrumented = std::move(attached.command);
      owned_prompt_file = std::move(attached.owned_prompt_file);
    }
  } catch (std::exception const& error) {
    cleanup_owned_prompt_file(owned_prompt_file);
    set_status_notice(std::string("Failed to prepare agent launch: ") + error.what());
    return {.session_id = std::nullopt,
            .command = {},
            .owned_prompt_file = std::nullopt,
            .error = notice};
  }

  registry.add(
      AgentSessionRegistration{
          .id = session_id,
          .provider = provider,
          .provider_session_id = std::nullopt,
          .location = location,
          .spawned_by = std::move(provenance.spawned_by),
          .ledger_item_id = std::move(provenance.ledger_item_id),
          .spawn_depth = provenance.spawn_depth,
      },
      now);
  if (initial_prompt.has_value() && !initial_prompt->empty()) {
    static_cast<void>(registry.update_prompt_snippet(session_id, *initial_prompt));
  }
  navigator.invalidate();
  try {
    persist();
  } catch (std::exception const& error) {
    cleanup_owned_prompt_file(owned_prompt_file);
    static_cast<void>(registry.discard_unidentified_launch(session_id));
    navigator.invalidate();
    set_status_notice(std::string("Failed to save agent registry: ") + error.what());
    return {.session_id = std::nullopt,
            .command = {},
            .owned_prompt_file = std::nullopt,
            .error = notice};
  }
  return {.session_id = session_id,
          .command = std::move(instrumented),
          .owned_prompt_file = std::move(owned_prompt_file),
          .error = std::nullopt};
}

AgentSessionId AgentSessionRuntime::register_cli_launch(AgentProvider const provider,
                                                        AgentSessionLocation const& location,
                                                        AgentSessionTimestamp const now) {
  AgentSessionId const session_id = allocate_session_id();
  registry.add(
      AgentSessionRegistration{
          .id = session_id,
          .provider = provider,
          .provider_session_id = std::nullopt,
          .location = location,
      },
      now);
  navigator.invalidate();
  // R11-H2: CLI registration is invoked via workspace IPC from the parent event loop; keep the
  // in-memory session coherent and surface a notice instead of throwing out of the IPC handler.
  persist_best_effort("register_cli_launch");
  return session_id;
}

void AgentSessionRuntime::rollback_launch(AgentSessionId const& id, bool const allow_identified) {
  if (registry.discard_launch(id, allow_identified)) {
    clear_pending_archive_if_not_working();
    navigator.invalidate();
    persist_best_effort("rollback_launch");
  }
}

AgentProviderEventRouteResult AgentSessionRuntime::handle_provider_event(
    std::string_view const raw_message, AgentProviderEventRouteContext const& context) {
  AgentProviderEventRouteContext enriched = context;
  if (!enriched.allocate_session_id) {
    enriched.allocate_session_id = [this]() { return allocate_session_id(); };
  }
  AgentProviderEventRouteResult const result =
      route_forwarded_provider_event(registry, raw_message, enriched);
  if (result.state_changed) {
    clear_pending_archive_if_not_working();
    navigator.invalidate();
    persist_best_effort("handle_provider_event");
  }
  return result;
}

bool AgentSessionRuntime::handle_program_status(std::string_view const tray_key,
                                                PaneId const pane_id,
                                                OscProgramStatusEvent const& event,
                                                bool const pane_visible,
                                                AgentSessionTimestamp const now) {
  AgentSession const* const active = registry.find_active_for_pane(tray_key, pane_id);
  if (active == nullptr || !program_status_matches_provider(active->provider, event.app)) {
    return false;
  }
  AgentSessionId const session_id = active->id;
  AgentSessionState const current_state = active->state;
  bool changed = false;

  switch (event.state) {
    case OscProgramState::BLOCKED:
      changed = registry.input_required(
          session_id, needs_action_reason_for_blocked_kind(event.blocked_kind), now);
      break;
    case OscProgramState::WORKING:
      if (current_state == AgentSessionState::NEEDS_ACTION) {
        changed = registry.input_resolved(session_id, now);
      } else if (current_state == AgentSessionState::SEEN_IDLE ||
                 current_state == AgentSessionState::UNREAD_FINISHED) {
        changed = registry.turn_started(session_id, now);
      } else {
        static_cast<void>(registry.record_activity(session_id, now));
      }
      break;
    case OscProgramState::ERROR:
      changed =
          registry.input_required(session_id, AgentNeedsActionReason::RECOVERABLE_FAILURE, now);
      break;
    case OscProgramState::DONE:
      if (current_state == AgentSessionState::WORKING ||
          current_state == AgentSessionState::NEEDS_ACTION) {
        changed = registry.turn_completed(session_id, pane_visible, now);
      } else {
        static_cast<void>(registry.record_activity(session_id, now));
      }
      break;
    case OscProgramState::IDLE:
    case OscProgramState::CLEAR:
      if (current_state == AgentSessionState::NEEDS_ACTION) {
        changed = registry.turn_completed(session_id, /*pane_visible=*/true, now);
      } else if (current_state == AgentSessionState::WORKING) {
        changed = registry.turn_completed(session_id, pane_visible, now);
      }
      break;
  }

  if (changed) {
    clear_pending_archive_if_not_working();
    navigator.invalidate();
    persist_best_effort("handle_pane_status_signal");
  }
  return changed;
}

std::size_t AgentSessionRuntime::report_visible_panes(std::string_view const tray_key,
                                                      std::span<PaneId const> const pane_ids,
                                                      AgentSessionTimestamp const now) {
  std::size_t const acknowledged = registry.mark_visible_panes(tray_key, pane_ids, now);
  if (acknowledged > 0U) {
    // Deliberately do NOT invalidate the quick-jump cycle on B -> D seen acknowledgements.
    persist_best_effort("report_visible_panes");
  }
  return acknowledged;
}

bool AgentSessionRuntime::acknowledge_focused_pane(std::string_view const tray_key,
                                                   PaneId const pane_id,
                                                   AgentSessionTimestamp const now) {
  std::array<PaneId, 1> const focused{pane_id};
  bool const acknowledged = report_visible_panes(tray_key, focused, now) > 0U;
  record_pane_activity(tray_key, pane_id, now);
  return acknowledged;
}

void AgentSessionRuntime::record_pane_activity(std::string_view const tray_key,
                                               PaneId const pane_id,
                                               AgentSessionTimestamp const now) {
  AgentSession const* const active = registry.find_active_for_pane(tray_key, pane_id);
  if (active == nullptr) {
    return;
  }
  static_cast<void>(registry.record_activity(active->id, now));
}

std::optional<AgentSession> AgentSessionRuntime::quick_jump(std::string_view const current_tray_key,
                                                            PaneId const current_pane_id) {
  clear_status_notice();
  std::optional<AgentSessionId> current_id;
  if (AgentSession const* const current =
          registry.find_active_for_pane(current_tray_key, current_pane_id);
      current != nullptr) {
    current_id = current->id;
  }
  std::optional<AgentSessionId> const target_id = navigator.next(registry, current_id);
  if (!target_id.has_value()) {
    set_status_notice("No other eligible agent session");
    return std::nullopt;
  }
  AgentSession const* const target = registry.find(*target_id);
  if (target == nullptr) {
    return std::nullopt;
  }
  return *target;
}

bool AgentSessionRuntime::toggle_side_pane() noexcept {
  side_pane_visible = !side_pane_visible;
  return side_pane_visible;
}

void AgentSessionRuntime::set_side_pane_open(bool const open) noexcept { side_pane_visible = open; }

bool AgentSessionRuntime::toggle_priority(AgentSessionId const& id) {
  notice.reset();
  if (!registry.toggle_priority(id)) {
    return false;
  }
  navigator.invalidate();
  persist_best_effort("toggle_priority");
  return true;
}

bool AgentSessionRuntime::move_priority(AgentSessionId const& id,
                                        AgentPriorityDirection const direction) {
  notice.reset();
  if (!registry.move_priority(id, direction)) {
    return false;
  }
  navigator.invalidate();
  persist_best_effort("move_priority");
  return true;
}

void AgentSessionRuntime::clear_pending_archive_if_not_working() noexcept {
  if (!pending_archive_id.has_value()) {
    return;
  }
  AgentSession const* const pending = registry.find(*pending_archive_id);
  if (pending == nullptr || pending->state != AgentSessionState::WORKING) {
    pending_archive_id.reset();
    pending_archive_generation = 0U;
  }
}

AgentArchiveOutcome AgentSessionRuntime::request_archive(AgentSessionId const& id,
                                                         AgentSessionTimestamp const now) {
  clear_status_notice();
  AgentSession const* const session = registry.find(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED) {
    return AgentArchiveOutcome::NOT_FOUND;
  }
  if (session->state == AgentSessionState::WORKING) {
    clear_pending_archive_if_not_working();
    if (pending_archive_id.has_value() && *pending_archive_id != id) {
      set_status_notice("Confirm or cancel pending archive of " + pending_archive_id->value() +
                        " first.");
      return AgentArchiveOutcome::NEEDS_CONFIRMATION;
    }
    pending_archive_id = id;
    pending_archive_generation = next_archive_generation++;
    return AgentArchiveOutcome::NEEDS_CONFIRMATION;
  }
  if (pending_archive_id == id) {
    pending_archive_id.reset();
    pending_archive_generation = 0U;
  }
  if (registry.archive(id, AgentArchiveReason::EXPLICIT, now)) {
    navigator.invalidate();
    persist_best_effort("request_archive");
    return AgentArchiveOutcome::ARCHIVED;
  }
  return AgentArchiveOutcome::NOT_FOUND;
}

AgentArchiveResolution AgentSessionRuntime::resolve_archive_confirmation(
    AgentArchiveConfirmationInput const& input, AgentSessionTimestamp const now) {
  clear_pending_archive_if_not_working();
  if (!pending_archive_id.has_value()) {
    return {};
  }
  if (!input.expected_id.has_value() || *input.expected_id != *pending_archive_id) {
    return {.archived = false, .rejected = true, .location_to_interrupt = std::nullopt};
  }
  if (!input.expected_generation.has_value() || *input.expected_generation == 0U ||
      *input.expected_generation != pending_archive_generation) {
    return {.archived = false, .rejected = true, .location_to_interrupt = std::nullopt};
  }
  AgentSessionId const target_id = *pending_archive_id;
  cancel_archive_confirmation();
  if (!input.confirmed) {
    return {};
  }
  std::optional<AgentSessionLocation> interrupt_location;
  if (AgentSession const* const session = registry.find(target_id);
      session != nullptr && session->state != AgentSessionState::ARCHIVED) {
    interrupt_location = session->location;
  }
  if (!registry.archive(target_id, AgentArchiveReason::EXPLICIT, now)) {
    return {};
  }
  navigator.invalidate();
  persist_best_effort("resolve_archive_confirmation");
  return {
      .archived = true, .rejected = false, .location_to_interrupt = std::move(interrupt_location)};
}

void AgentSessionRuntime::cancel_archive_confirmation() noexcept {
  pending_archive_id.reset();
  pending_archive_generation = 0U;
}

std::size_t AgentSessionRuntime::archive_tray(std::string_view const tray_key,
                                              AgentSessionTimestamp const now) {
  std::size_t const archived = registry.archive_tray_sessions(tray_key, now);
  if (archived > 0U) {
    if (pending_archive_id.has_value()) {
      AgentSession const* const pending = registry.find(*pending_archive_id);
      if (pending == nullptr || pending->state == AgentSessionState::ARCHIVED) {
        cancel_archive_confirmation();
      }
    }
    navigator.invalidate();
    persist_best_effort("archive_tray");
  }
  return archived;
}

bool AgentSessionRuntime::reconcile_pane_returned_to_prompt(std::string_view const tray_key,
                                                            PaneId const pane_id,
                                                            AgentSessionTimestamp const now) {
  AgentSession const* const active = registry.find_active_for_pane(tray_key, pane_id);
  if (active == nullptr) {
    return false;
  }
  AgentSessionId const session_id = active->id;
  if (!active->provider_session_id.has_value()) {
    if (pending_archive_id == session_id) {
      cancel_archive_confirmation();
    }
    std::string const provider_name(agent_provider_display_name(active->provider));
    if (registry.discard_unidentified_launch(session_id)) {
      set_status_notice(provider_name + " exited before starting a session");
      navigator.invalidate();
      persist_best_effort("reconcile_pane_returned_to_prompt_unidentified");
      return true;
    }
    return false;
  }
  if (active->state == AgentSessionState::NEEDS_ACTION &&
      active->needs_action_reason == AgentNeedsActionReason::INTERRUPTED) {
    return false;
  }
  bool const was_live_turn =
      active->state == AgentSessionState::WORKING ||
      (active->state == AgentSessionState::NEEDS_ACTION &&
       (active->needs_action_reason == AgentNeedsActionReason::PERMISSION ||
        active->needs_action_reason == AgentNeedsActionReason::STRUCTURED_INPUT));

  if (pending_archive_id == session_id) {
    cancel_archive_confirmation();
  }
  bool const changed =
      was_live_turn ? registry.input_required(session_id, AgentNeedsActionReason::INTERRUPTED, now)
                    : registry.mark_closed(session_id, now);
  if (changed) {
    navigator.invalidate();
    persist_best_effort("reconcile_pane_returned_to_prompt");
    return true;
  }
  return false;
}

std::size_t AgentSessionRuntime::reconcile_missing_panes(
    std::function<bool(std::string_view tray_key)> const& tray_exists,
    std::function<bool(std::string_view tray_key, PaneId pane_id)> const& pane_exists,
    AgentSessionTimestamp const now) {
  std::size_t reconciled = 0U;
  std::vector<AgentSession> const snapshot_sessions = registry.snapshot().sessions;
  for (AgentSession const& session : snapshot_sessions) {
    if (session.state == AgentSessionState::ARCHIVED ||
        session.state == AgentSessionState::CLOSED) {
      continue;
    }
    if (!tray_exists(session.location.tray_key) ||
        pane_exists(session.location.tray_key, session.location.pane_id)) {
      continue;
    }
    if (!session.provider_session_id.has_value()) {
      if (pending_archive_id == session.id) {
        cancel_archive_confirmation();
      }
      if (registry.discard_unidentified_launch(session.id)) {
        ++reconciled;
      }
      continue;
    }
    if (session.state == AgentSessionState::NEEDS_ACTION &&
        session.needs_action_reason == AgentNeedsActionReason::INTERRUPTED) {
      continue;
    }
    bool const was_live_turn =
        session.state == AgentSessionState::WORKING ||
        (session.state == AgentSessionState::NEEDS_ACTION &&
         (session.needs_action_reason == AgentNeedsActionReason::PERMISSION ||
          session.needs_action_reason == AgentNeedsActionReason::STRUCTURED_INPUT));
    if (pending_archive_id == session.id) {
      cancel_archive_confirmation();
    }
    bool const changed = was_live_turn ? registry.input_required(
                                             session.id, AgentNeedsActionReason::INTERRUPTED, now)
                                       : registry.mark_closed(session.id, now);
    if (changed) {
      ++reconciled;
    }
  }
  if (reconciled > 0U) {
    navigator.invalidate();
    persist_best_effort("reconcile_missing_panes");
  }
  return reconciled;
}

std::size_t AgentSessionRuntime::reconcile_exited_pane_processes(
    std::function<bool(std::string_view tray_key, PaneId pane_id)> const&
        pane_has_foreground_process,
    AgentSessionTimestamp const now, std::int64_t const launch_grace_ms) {
  std::size_t reconciled = 0U;
  std::vector<AgentSession> const snapshot_sessions = registry.snapshot().sessions;
  for (AgentSession const& session : snapshot_sessions) {
    if (session.state == AgentSessionState::ARCHIVED ||
        session.state == AgentSessionState::CLOSED) {
      continue;
    }
    if (session.state == AgentSessionState::NEEDS_ACTION &&
        session.needs_action_reason == AgentNeedsActionReason::INTERRUPTED) {
      continue;
    }
    if (pane_has_foreground_process(session.location.tray_key, session.location.pane_id)) {
      continue;
    }
    std::int64_t const since_state_ms =
        now.milliseconds_since_epoch() - session.state_entered_at.milliseconds_since_epoch();
    std::int64_t const since_activity_ms =
        now.milliseconds_since_epoch() - session.last_activity_at.milliseconds_since_epoch();
    if (since_state_ms < launch_grace_ms && since_activity_ms < launch_grace_ms) {
      continue;
    }
    if (!session.provider_session_id.has_value()) {
      if (pending_archive_id == session.id) {
        cancel_archive_confirmation();
      }
      std::string const provider_name(agent_provider_display_name(session.provider));
      if (registry.discard_unidentified_launch(session.id)) {
        set_status_notice(provider_name + " exited before starting a session");
        ++reconciled;
      }
      continue;
    }
    bool const was_live_turn =
        session.state == AgentSessionState::WORKING ||
        (session.state == AgentSessionState::NEEDS_ACTION &&
         (session.needs_action_reason == AgentNeedsActionReason::PERMISSION ||
          session.needs_action_reason == AgentNeedsActionReason::STRUCTURED_INPUT));
    if (pending_archive_id == session.id) {
      cancel_archive_confirmation();
    }
    bool const changed = was_live_turn ? registry.input_required(
                                             session.id, AgentNeedsActionReason::INTERRUPTED, now)
                                       : registry.mark_closed(session.id, now);
    if (changed) {
      ++reconciled;
    }
  }
  if (reconciled > 0U) {
    navigator.invalidate();
    persist_best_effort("reconcile_missing_panes");
  }
  return reconciled;
}

std::size_t AgentSessionRuntime::run_periodic_maintenance(AgentSessionTimestamp const now) {
  std::size_t const expired = registry.archive_idle_sessions(AgentIdleExpiry{
      .cutoff = AgentSessionTimestamp(now.milliseconds_since_epoch() - AGENT_IDLE_EXPIRY_MS),
      .archived_at = now,
  });
  std::size_t const stale = registry.mark_stale_working_sessions(AgentStaleWorkingCheck{
      .cutoff = AgentSessionTimestamp(now.milliseconds_since_epoch() - AGENT_STALE_WORKING_MS),
      .detected_at = now,
  });
  if (expired > 0U || stale > 0U) {
    clear_pending_archive_if_not_working();
    navigator.invalidate();
    persist_best_effort("reap_expired_and_stale");
  }
  return expired + stale;
}

AgentResumePlan AgentSessionRuntime::prepare_resume(AgentSessionId const& id,
                                                    AgentSessionLocation const& target_location,
                                                    AgentProviderEventChannel const& channel) {
  clear_status_notice();
  AgentSession const* const session = registry.find(id);
  if (session == nullptr) {
    set_status_notice("Agent session not found");
    return {.session_id = std::nullopt,
            .preferred_location = std::nullopt,
            .command = {},
            .error = notice};
  }
  std::optional<std::vector<std::string>> const base_command =
      agent_resume_command(*session, provider_commands);
  if (!base_command.has_value()) {
    mark_resume_failure(id, AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE,
                        "Resume unavailable: provider session ID missing");
    return {
        .session_id = id, .preferred_location = session->location, .command = {}, .error = notice};
  }
  if (!target_location.workspace_path.empty()) {
    std::error_code error;
    if (!std::filesystem::exists(target_location.workspace_path, error)) {
      mark_resume_failure(id, AgentResumeFailureReason::WORKSPACE_UNAVAILABLE,
                          "Resume unavailable: workspace directory no longer exists");
      return {.session_id = id,
              .preferred_location = session->location,
              .command = {},
              .error = notice};
    }
  }

  std::vector<std::string> instrumented = channel.instrument_command(AgentCommandInstrumentation{
      .command = *base_command,
      .launch_id = session->id,
      .provider = session->provider,
      .tray_key = target_location.tray_key,
      .pane_id = target_location.pane_id,
      .spawn_depth = session->spawn_depth,
      .ledger_item_id = session->ledger_item_id,
      .workspace_path = target_location.workspace_path,
  });
  return {.session_id = id,
          .preferred_location = target_location,
          .command = std::move(instrumented),
          .error = std::nullopt};
}

bool AgentSessionRuntime::commit_resume(AgentSessionId const& id,
                                        AgentSessionLocation const& target_location,
                                        AgentSessionTimestamp const now) {
  if (registry.find(id) == nullptr) {
    return false;
  }
  bool changed = registry.relocate(id, target_location);
  changed = registry.resume(id, now) || changed;
  navigator.invalidate();
  persist();
  return changed;
}

void AgentSessionRuntime::mark_resume_failure(AgentSessionId const& id,
                                              AgentResumeFailureReason const reason,
                                              std::string notice_text) {
  set_status_notice(std::move(notice_text));
  if (registry.mark_resume_failure(id, reason)) {
    try {
      persist();
    } catch (std::exception const& error) {
      set_status_notice(notice.value_or("Resume failed") +
                        " (registry save failed: " + error.what() + ")");
    }
  }
}

AgentSession const* AgentSessionRuntime::find(AgentSessionId const& id) const {
  return registry.find(id);
}

AgentSession const* AgentSessionRuntime::find_active_for_pane(std::string_view const tray_key,
                                                              PaneId const pane_id) const {
  return registry.find_active_for_pane(tray_key, pane_id);
}

std::vector<AgentSession const*> AgentSessionRuntime::ordered_active_sessions() const {
  return registry.ordered_active_sessions();
}

std::vector<AgentSession const*> AgentSessionRuntime::ordered_active_sessions_by_recency() const {
  return registry.ordered_active_sessions_by_recency();
}

std::vector<AgentSession const*> AgentSessionRuntime::ordered_archived_sessions() const {
  return registry.ordered_archived_sessions();
}

std::optional<std::size_t> AgentSessionRuntime::priority_rank(AgentSessionId const& id) const {
  return registry.priority_rank(id);
}

AgentAttentionCounts AgentSessionRuntime::attention_counts() const {
  return registry.attention_counts();
}

void AgentSessionRuntime::set_status_notice(std::string text) {
  if (text.empty()) {
    clear_status_notice();
  } else {
    notice = std::move(text);
    notice_updated_at = std::chrono::steady_clock::now();
  }
}

void AgentSessionRuntime::clear_status_notice() noexcept {
  notice.reset();
  notice_updated_at = {};
}

std::size_t AgentSessionRuntime::update_tray_labels(
    std::function<std::string(std::string_view tray_key)> const& label_for_tray_key) {
  std::size_t const updated = registry.update_tray_labels(label_for_tray_key);
  if (updated > 0U) {
    persist_best_effort("update_tray_labels");
  }
  return updated;
}

void AgentSessionRuntime::record_historical_session_id_floor(AgentSessionId const& id) {
  constexpr std::string_view PREFIX = "agent-";
  std::string_view const raw = id.value();
  if (!raw.starts_with(PREFIX)) {
    return;
  }
  std::string_view const suffix = raw.substr(PREFIX.size());
  std::uint64_t parsed = 0U;
  auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), parsed);
  if (ec != std::errc{} || ptr != suffix.data() + suffix.size()) {
    return;
  }
  std::uint64_t const floor_next = parsed + 1U;
  if (floor_next <= next_session_sequence) {
    return;
  }
  next_session_sequence = floor_next;
  registry.advance_next_session_sequence(next_session_sequence);
  try {
    persist();
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: failed to persist session sequence floor: " << error.what()
              << '\n';
  }
}

}  // namespace moe::parent
