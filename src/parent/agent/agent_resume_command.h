#pragma once

#include <chrono>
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
inline constexpr std::chrono::seconds DEFAULT_STALE_PROMPT_FILE_AGE = std::chrono::hours(24);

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

std::size_t cleanup_stale_prompt_files(
    std::chrono::seconds max_age = DEFAULT_STALE_PROMPT_FILE_AGE,
    std::optional<std::filesystem::path> const& prompt_directory = std::nullopt);

void cleanup_prompt_file_from_command(std::vector<std::string> const& command);

}  // namespace moe::parent
