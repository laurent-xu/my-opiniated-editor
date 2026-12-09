#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session.h"

namespace moe::parent {

inline constexpr std::size_t MAX_INLINE_AGENT_PROMPT_BYTES = 256U;
inline constexpr std::size_t MAX_EXECVE_AGENT_PROMPT_BYTES = std::size_t{120U} * 1024U;

struct AgentProviderCommands {
  std::vector<std::string> codex{"codex"};
  std::vector<std::string> claude_code{"claude"};
  std::vector<std::string> antigravity{"agy", "--remote-control"};
};

[[nodiscard]] std::vector<std::string> agent_launch_command(AgentProvider provider,
                                                            AgentProviderCommands const& commands);

[[nodiscard]] std::vector<std::string> attach_agent_initial_prompt(
    std::vector<std::string> instrumented_command, AgentProvider provider,
    std::string_view initial_prompt,
    std::optional<std::filesystem::path> const& prompt_directory = std::nullopt);

[[nodiscard]] std::optional<std::vector<std::string>> agent_resume_command(
    AgentSession const& session, AgentProviderCommands const& commands);

}  // namespace moe::parent
