#pragma once

#include <optional>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session.h"

namespace moe::parent {

struct AgentProviderCommands {
  std::vector<std::string> codex{"codex"};
  std::vector<std::string> claude_code{"claude"};
  std::vector<std::string> antigravity{"agy", "--remote-control"};
};

[[nodiscard]] std::vector<std::string> agent_launch_command(AgentProvider provider,
                                                            AgentProviderCommands const& commands);

[[nodiscard]] std::optional<std::vector<std::string>> agent_resume_command(
    AgentSession const& session, AgentProviderCommands const& commands);

}  // namespace moe::parent
