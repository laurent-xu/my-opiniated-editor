#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "src/parent/agent/agent_session_registry.h"

namespace moe::parent {

struct AgentProviderEventRouteContext {
  AgentSessionTimestamp received_at;
  std::function<bool(std::string_view tray_key, PaneId pane_id)> is_pane_visible;
  std::function<std::optional<AgentSessionLocation>(std::string_view tray_key, PaneId pane_id)>
      resolve_pane_location;
  std::function<AgentSessionId()> allocate_session_id;
  // R13-H3: When true for an unidentified launch_id (such as a pending or bound discussion
  // handoff), colliding with an existing native provider session ID MUST fail closed without
  // discarding the protected launch registration or mutating/relocating the existing session.
  std::function<bool(AgentSessionId const& launch_id)> reject_provider_session_collision = nullptr;
  // R14-H3: When true for a launch_id (such as a rolled-back/rejected discussion handoff), any
  // late or shutdown-time hook carrying that launch_id is ignored BEFORE native-ID fallback or
  // manual adoption can relocate/mutate an existing session.
  std::function<bool(AgentSessionId const& launch_id)> is_revoked_launch = nullptr;
};

struct AgentProviderEventRouteResult {
  bool state_changed = false;
  bool activity_updated = false;
  bool turn_finished = false;
  std::optional<AgentSessionId> session_id = std::nullopt;
  std::optional<std::string> error = std::nullopt;
  bool provider_session_collision = false;
  std::optional<AgentSessionId> colliding_launch_id = std::nullopt;
  std::optional<AgentSessionId> existing_session_id = std::nullopt;
};

[[nodiscard]] AgentProviderEventRouteResult route_forwarded_provider_event(
    AgentSessionRegistry& registry, std::string_view raw_message,
    AgentProviderEventRouteContext const& context);

}  // namespace moe::parent
