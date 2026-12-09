#pragma once

#include <cstdint>
#include <optional>
#include <variant>

#include "src/parent/agent/agent_session.h"

namespace moe::parent {

enum class AgentTurnOutcome : std::uint8_t {
  COMPLETED,
  INTERRUPTED,
  FAILED,
};

struct AgentSessionStarted {
  AgentSessionRegistration registration;
  AgentSessionTimestamp at;
};

struct AgentTurnStarted {
  AgentSessionId session_id;
  AgentSessionTimestamp at;
};

struct AgentInputRequired {
  AgentSessionId session_id;
  AgentNeedsActionReason reason;
  AgentSessionTimestamp at;
};

struct AgentInputResolved {
  AgentSessionId session_id;
  AgentSessionTimestamp at;
};

struct AgentTurnCompleted {
  AgentSessionId session_id;
  AgentTurnOutcome outcome;
  bool pane_visible;
  AgentSessionTimestamp at;
};

struct AgentSessionEnded {
  AgentSessionId session_id;
  bool pane_visible = false;
  AgentSessionTimestamp at;
};

struct AgentActivityObserved {
  AgentSessionId session_id;
  AgentSessionTimestamp at;
};

using AgentLifecycleEvent =
    std::variant<AgentSessionStarted, AgentTurnStarted, AgentInputRequired, AgentInputResolved,
                 AgentTurnCompleted, AgentSessionEnded, AgentActivityObserved>;

}  // namespace moe::parent
