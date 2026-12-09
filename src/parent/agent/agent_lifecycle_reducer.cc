#include "src/parent/agent/agent_lifecycle_reducer.h"

#include <variant>

namespace moe::parent {
namespace {

struct EventVisitor {
  AgentSessionRegistry& registry;

  bool operator()(AgentSessionStarted const& event) const {
    if (registry.find(event.registration.id) != nullptr) {
      bool changed = false;
      if (event.registration.provider_session_id.has_value()) {
        changed = registry.attach_provider_session_id(event.registration.id,
                                                      *event.registration.provider_session_id) ||
                  changed;
      }
      changed = registry.relocate(event.registration.id, event.registration.location) || changed;
      changed = registry.record_activity(event.registration.id, event.at) || changed;
      return changed;
    }
    registry.add(event.registration, event.at);
    return true;
  }

  bool operator()(AgentTurnStarted const& event) const {
    return registry.turn_started(event.session_id, event.at);
  }

  bool operator()(AgentInputRequired const& event) const {
    return registry.input_required(event.session_id, event.reason, event.at);
  }

  bool operator()(AgentInputResolved const& event) const {
    if (registry.input_resolved(event.session_id, event.at)) {
      return true;
    }
    AgentSession const* const session = registry.find(event.session_id);
    if (session != nullptr && session->state == AgentSessionState::WORKING) {
      return registry.record_activity(event.session_id, event.at);
    }
    return false;
  }

  bool operator()(AgentTurnCompleted const& event) const {
    switch (event.outcome) {
      case AgentTurnOutcome::COMPLETED:
        return registry.turn_completed(event.session_id, event.pane_visible, event.at);
      case AgentTurnOutcome::INTERRUPTED:
        return registry.input_required(event.session_id, AgentNeedsActionReason::INTERRUPTED,
                                       event.at);
      case AgentTurnOutcome::FAILED:
        return registry.input_required(event.session_id,
                                       AgentNeedsActionReason::RECOVERABLE_FAILURE, event.at);
    }
    return false;
  }

  bool operator()(AgentSessionEnded const& event) const {
    AgentSession const* const session = registry.find(event.session_id);
    if (session == nullptr || session->state == AgentSessionState::ARCHIVED) {
      return false;
    }
    if (session->state == AgentSessionState::WORKING) {
      return registry.turn_completed(event.session_id, event.pane_visible, event.at);
    }
    return registry.record_activity(event.session_id, event.at);
  }

  bool operator()(AgentActivityObserved const& event) const {
    return registry.record_activity(event.session_id, event.at);
  }
};

}  // namespace

bool apply_agent_lifecycle_event(AgentSessionRegistry& registry, AgentLifecycleEvent const& event) {
  return std::visit(EventVisitor{.registry = registry}, event);
}

}  // namespace moe::parent
