#include "src/parent/agent/agent_provider_event_router.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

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
            .session_id = std::nullopt,
            .error = "invalid forwarded provider event: " + std::string(status.message())};
  }

  AgentProvider const provider = parse_agent_provider_wire_name(envelope.provider())
                                     .value_or(infer_provider_from_payload(envelope.payload()));
  std::optional<ProviderSessionId> const extracted_provider_id =
      extract_provider_session_id(provider, envelope.payload());

  AgentSession const* target = nullptr;
  if (is_valid_agent_identifier(envelope.launch_id())) {
    target = registry.find(AgentSessionId(envelope.launch_id()));
  }
  if (target == nullptr && extracted_provider_id.has_value()) {
    target = registry.find(provider, *extracted_provider_id);
  }

  bool state_changed = false;
  if (target == nullptr) {
    // Best-effort adoption for manually started agents when tray & pane identity are available.
    std::optional<PaneId> const pane_id = PaneId::from_value(envelope.pane_id());
    if (!pane_id.has_value() || envelope.tray_key().empty() || !extracted_provider_id.has_value() ||
        !context.resolve_pane_location || !context.allocate_session_id) {
      return {.state_changed = false, .session_id = std::nullopt, .error = std::nullopt};
    }
    std::optional<AgentSessionLocation> const location =
        context.resolve_pane_location(envelope.tray_key(), *pane_id);
    if (!location.has_value()) {
      return {.state_changed = false, .session_id = std::nullopt, .error = std::nullopt};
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
    return {.state_changed = state_changed, .session_id = std::nullopt, .error = std::nullopt};
  }

  AgentSessionId const session_id = target->id;
  if (extracted_provider_id.has_value()) {
    state_changed =
        registry.attach_provider_session_id(session_id, *extracted_provider_id) || state_changed;
  }

  bool const pane_visible =
      context.is_pane_visible &&
      context.is_pane_visible(target->location.tray_key, target->location.pane_id);
  ProviderHookParseResult const parsed = parse_provider_hook_payload(
      ProviderHookParseContext{
          .session_id = session_id,
          .provider = target->provider,
          .received_at = context.received_at,
          .pane_visible = pane_visible,
      },
      envelope.payload());

  if (parsed.error.has_value()) {
    return {.state_changed = state_changed, .session_id = session_id, .error = parsed.error};
  }
  if (parsed.event.has_value()) {
    state_changed = apply_agent_lifecycle_event(registry, *parsed.event) || state_changed;
  }
  return {.state_changed = state_changed, .session_id = session_id, .error = std::nullopt};
}

}  // namespace moe::parent
