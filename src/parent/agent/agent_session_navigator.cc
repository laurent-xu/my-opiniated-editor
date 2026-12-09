#include "src/parent/agent/agent_session_navigator.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace moe::parent {

void AgentSessionNavigator::invalidate() noexcept {
  cycle.clear();
  next_index = 0U;
  cycle_valid = false;
}

bool AgentSessionNavigator::is_eligible(AgentSession const& session) noexcept {
  return session.state == AgentSessionState::NEEDS_ACTION ||
         session.state == AgentSessionState::UNREAD_FINISHED ||
         session.state == AgentSessionState::SEEN_IDLE;
}

void AgentSessionNavigator::rebuild_cycle(AgentSessionRegistry const& registry) {
  cycle.clear();
  for (AgentSession const* const session : registry.ordered_active_sessions()) {
    if (is_eligible(*session)) {
      cycle.push_back(session->id);
    }
  }
  next_index = 0U;
  cycle_valid = true;
}

std::optional<AgentSessionId> AgentSessionNavigator::next(
    AgentSessionRegistry const& registry, std::optional<AgentSessionId> const& current_session_id) {
  if (!cycle_valid) {
    rebuild_cycle(registry);
  }
  if (cycle.empty()) {
    return std::nullopt;
  }

  std::size_t const total = cycle.size();
  for (std::size_t step = 0U; step < total; ++step) {
    std::size_t const index = (next_index + step) % total;
    AgentSessionId const& candidate_id = cycle[index];
    AgentSession const* const session = registry.find(candidate_id);
    if (session == nullptr || !is_eligible(*session)) {
      continue;
    }
    if (current_session_id.has_value() && candidate_id == *current_session_id) {
      continue;
    }
    next_index = (index + 1U) % total;
    return candidate_id;
  }
  return std::nullopt;
}

}  // namespace moe::parent
