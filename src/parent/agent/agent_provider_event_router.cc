#include "src/parent/agent/agent_provider_event_router.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "google/protobuf/json/json.h"
#include "src/parent/agent/agent_lifecycle_reducer.h"
#include "src/parent/agent/provider_event_wire.pb.h"
#include "src/parent/agent/provider_hook_adapter.h"

namespace moe::parent {
namespace {

AgentProvider infer_provider_from_payload(std::string_view const payload) {
  if (payload.find("\"conversationId\"") != std::string_view::npos ||
      payload.find("\"hookEventName\"") != std::string_view::npos) {
    return AgentProvider::ANTIGRAVITY;
  }
  return AgentProvider::CLAUDE_CODE;
}

}  // namespace

AgentProviderEventRouteResult route_forwarded_provider_event(
    AgentSessionRegistry& registry, std::string_view const raw_message,
    AgentProviderEventRouteContext const& context) {
  agent_wire::ForwardedProviderEvent envelope;
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  if (absl::Status const status =
          google::protobuf::json::JsonStringToMessage(raw_message, &envelope, options);
      !status.ok()) {
    return {.state_changed = false,
            .activity_updated = false,
            .session_id = std::nullopt,
            .error = "invalid forwarded provider event: " + std::string(status.message())};
  }

  AgentProvider const provider = parse_agent_provider_wire_name(envelope.provider())
                                     .value_or(infer_provider_from_payload(envelope.payload()));
  std::optional<ProviderSessionId> const extracted_provider_id =
      extract_provider_session_id(provider, envelope.payload());

  bool matched_by_launch_id = false;
  AgentSession const* target = nullptr;
  if (is_valid_agent_identifier(envelope.launch_id())) {
    AgentSessionId const launch_id(envelope.launch_id());
    if (context.is_revoked_launch && context.is_revoked_launch(launch_id)) {
      return {.state_changed = false,
              .activity_updated = false,
              .session_id = std::nullopt,
              .error = "ignored event from revoked launch " + launch_id.value()};
    }
    target = registry.find(launch_id);
    matched_by_launch_id = target != nullptr;
  }
  if (target == nullptr && extracted_provider_id.has_value()) {
    target = registry.find(provider, *extracted_provider_id);
  }

  bool state_changed = false;
  bool activity_updated = false;
  if (matched_by_launch_id && target != nullptr && target->state != AgentSessionState::ARCHIVED &&
      !target->provider_session_id.has_value() && extracted_provider_id.has_value()) {
    if (AgentSession const* const existing = registry.find(provider, *extracted_provider_id);
        existing != nullptr && existing->id != target->id) {
      AgentSessionId const placeholder_id = target->id;
      AgentSessionId const existing_id = existing->id;
      if (context.reject_provider_session_collision &&
          context.reject_provider_session_collision(placeholder_id)) {
        return {
            .state_changed = false,
            .activity_updated = false,
            .session_id = std::nullopt,
            .error = "provider session ID already registered to existing MOE session " +
                     existing_id.value(),
            .provider_session_collision = true,
            .colliding_launch_id = placeholder_id,
            .existing_session_id = existing_id,
        };
      }
      if (registry.discard_unidentified_launch(placeholder_id)) {
        state_changed = true;
      }
      target = registry.find(existing_id);
      matched_by_launch_id = false;
    }
  }
  if (target == nullptr) {
    // Best-effort adoption for manually started agents when tray & pane identity are available.
    std::optional<PaneId> const pane_id = PaneId::from_value(envelope.pane_id());
    if (!pane_id.has_value() || envelope.tray_key().empty() || !extracted_provider_id.has_value() ||
        !context.resolve_pane_location || !context.allocate_session_id) {
      return {.state_changed = false,
              .activity_updated = false,
              .session_id = std::nullopt,
              .error = std::nullopt};
    }
    std::optional<AgentSessionLocation> const location =
        context.resolve_pane_location(envelope.tray_key(), *pane_id);
    if (!location.has_value()) {
      return {.state_changed = false,
              .activity_updated = false,
              .session_id = std::nullopt,
              .error = std::nullopt};
    }
    AgentSessionId const adopted_id = context.allocate_session_id();
    registry.add(
        AgentSessionRegistration{
            .id = adopted_id,
            .provider = provider,
            .provider_session_id = extracted_provider_id,
            .location = *location,
        },
        context.received_at);
    target = registry.find(adopted_id);
    state_changed = true;
  }

  if (target == nullptr) {
    return {.state_changed = state_changed,
            .activity_updated = activity_updated,
            .session_id = std::nullopt,
            .error = std::nullopt};
  }

  AgentSessionId const session_id = target->id;
  // Ignore lifecycle transitions from provider subagents that inherited MOE_AGENT_LAUNCH_ID
  // under a different provider conversation/session ID; only record activity on the parent session.
  if (matched_by_launch_id && target->provider_session_id.has_value() &&
      extracted_provider_id.has_value() && *extracted_provider_id != *target->provider_session_id) {
    activity_updated = registry.record_activity(session_id, context.received_at);
    return {.state_changed = false,
            .activity_updated = activity_updated,
            .session_id = session_id,
            .error = std::nullopt};
  }

  AgentSessionState const before_state = target->state;
  std::optional<AgentNeedsActionReason> const before_reason = target->needs_action_reason;
  AgentSessionTimestamp const before_activity = target->last_activity_at;

  std::optional<AgentSessionLocation> live_location;
  if (!matched_by_launch_id && context.resolve_pane_location && !envelope.tray_key().empty()) {
    if (std::optional<PaneId> const live_pane = PaneId::from_value(envelope.pane_id());
        live_pane.has_value()) {
      live_location = context.resolve_pane_location(envelope.tray_key(), *live_pane);
    }
  }
  bool const has_live_source_pane = !context.resolve_pane_location || live_location.has_value();

  AgentSessionLocation const& effective_location =
      live_location.has_value() ? *live_location : target->location;
  bool const pane_visible =
      context.is_pane_visible &&
      context.is_pane_visible(effective_location.tray_key, effective_location.pane_id);
  ProviderHookParseResult const parsed = parse_provider_hook_payload(
      ProviderHookParseContext{
          .session_id = session_id,
          .provider = target->provider,
          .received_at = context.received_at,
          .pane_visible = pane_visible,
      },
      envelope.payload());

  if (parsed.error.has_value()) {
    return {.state_changed = state_changed,
            .activity_updated = activity_updated,
            .session_id = session_id,
            .error = parsed.error};
  }

  bool const is_session_ended =
      parsed.event.has_value() && std::holds_alternative<AgentSessionEnded>(*parsed.event);
  bool const can_revive =
      !matched_by_launch_id && has_live_source_pane && !is_session_ended &&
      (target->state == AgentSessionState::ARCHIVED || target->state == AgentSessionState::CLOSED);
  if ((target->state == AgentSessionState::ARCHIVED && !can_revive) ||
      (target->state == AgentSessionState::CLOSED && !matched_by_launch_id && !can_revive)) {
    return {.state_changed = state_changed,
            .activity_updated = activity_updated,
            .session_id = session_id,
            .error = std::nullopt};
  }

  if (extracted_provider_id.has_value()) {
    state_changed =
        registry.attach_provider_session_id(session_id, *extracted_provider_id) || state_changed;
  }

  // If a known session was manually resumed in a different live pane (or revived from Archive),
  // relocate and un-archive it there immediately.
  if (!matched_by_launch_id && live_location.has_value()) {
    state_changed = registry.relocate(session_id, *live_location) || state_changed;
  }
  if (can_revive) {
    state_changed = registry.resume(session_id, context.received_at) || state_changed;
  }

  if (parsed.prompt_snippet.has_value()) {
    state_changed =
        registry.update_prompt_snippet(session_id, *parsed.prompt_snippet) || state_changed;
  }
  bool const is_turn_finished =
      parsed.event.has_value() && std::holds_alternative<AgentTurnCompleted>(*parsed.event);
  if (parsed.event.has_value()) {
    static_cast<void>(apply_agent_lifecycle_event(registry, *parsed.event));
  }

  if (AgentSession const* const after = registry.find(session_id); after != nullptr) {
    if (after->state != before_state || after->needs_action_reason != before_reason) {
      state_changed = true;
    }
    if (after->last_activity_at != before_activity) {
      activity_updated = true;
    }
  }
  return {.state_changed = state_changed,
          .activity_updated = activity_updated,
          .turn_finished = is_turn_finished,
          .session_id = session_id,
          .error = std::nullopt};
}

}  // namespace moe::parent
