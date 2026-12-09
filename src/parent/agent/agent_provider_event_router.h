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
};

struct AgentProviderEventRouteResult {
  bool state_changed = false;
  bool activity_updated = false;
  std::optional<AgentSessionId> session_id;
  std::optional<std::string> error;
};

[[nodiscard]] AgentProviderEventRouteResult route_forwarded_provider_event(
    AgentSessionRegistry& registry, std::string_view raw_message,
    AgentProviderEventRouteContext const& context);

}  // namespace moe::parent
