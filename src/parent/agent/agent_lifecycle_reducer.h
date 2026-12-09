#pragma once

#include "src/parent/agent/agent_lifecycle_event.h"
#include "src/parent/agent/agent_session_registry.h"

namespace moe::parent {

[[nodiscard]] bool apply_agent_lifecycle_event(AgentSessionRegistry& registry,
                                               AgentLifecycleEvent const& event);

}  // namespace moe::parent
