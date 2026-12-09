#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_registry.h"

namespace moe::parent {

class AgentSessionNavigator {
 public:
  void invalidate() noexcept;

  [[nodiscard]] std::optional<AgentSessionId> next(
      AgentSessionRegistry const& registry,
      std::optional<AgentSessionId> const& current_session_id = std::nullopt);

 private:
  [[nodiscard]] static bool is_eligible(AgentSession const& session) noexcept;
  void rebuild_cycle(AgentSessionRegistry const& registry);

  std::vector<AgentSessionId> cycle;
  std::size_t next_index = 0U;
  bool cycle_valid = false;
};

}  // namespace moe::parent
