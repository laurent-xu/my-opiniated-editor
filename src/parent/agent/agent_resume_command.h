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
inline constexpr std::string_view AGENT_PROMPT_FILE_LOADER_SCRIPT =
    R"(p=$(cat "$1"; printf x); rm -f "$1"; p=${p%x}; shift; exec "$@" "$p")";

struct AgentProviderCommands {
  std::vector<std::string> codex{"codex"};
  std::vector<std::string> claude_code{"claude"};
  std::vector<std::string> antigravity{"agy"};
};

struct AttachedAgentPromptCommand {
  std::vector<std::string> command;
  std::optional<std::filesystem::path> owned_prompt_file = std::nullopt;
};

[[nodiscard]] std::vector<std::string> agent_launch_command(AgentProvider provider,
                                                            AgentProviderCommands const& commands);

[[nodiscard]] AttachedAgentPromptCommand attach_agent_initial_prompt(
    std::vector<std::string> instrumented_command, AgentProvider provider,
    std::string_view initial_prompt,
    std::optional<std::filesystem::path> const& prompt_directory = std::nullopt);

[[nodiscard]] std::optional<std::vector<std::string>> agent_resume_command(
    AgentSession const& session, AgentProviderCommands const& commands);

std::size_t cleanup_stale_prompt_files(
    std::chrono::seconds max_age = DEFAULT_STALE_PROMPT_FILE_AGE,
    std::optional<std::filesystem::path> const& prompt_directory = std::nullopt);

void cleanup_owned_prompt_file(
    std::optional<std::filesystem::path> const& owned_prompt_file) noexcept;

}  // namespace moe::parent
