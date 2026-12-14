#include "src/parent/agent/agent_resume_command.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/private_temp_file.h"

namespace moe::parent {
namespace {

constexpr std::string_view PROMPT_FILE_PREFIX = "prompt-";

std::filesystem::path default_prompt_directory() {
  return base::default_user_private_directory("moe-prompts");
}

std::filesystem::path write_private_prompt_file(std::filesystem::path const& directory,
                                                std::string_view const bytes) {
  return base::create_private_temp_file(directory, PROMPT_FILE_PREFIX, bytes);
}

void append_prompt_flag(std::vector<std::string>& command, AgentProvider const provider) {
  switch (provider) {
    case AgentProvider::CODEX:
    case AgentProvider::CLAUDE_CODE:
      command.emplace_back("--");
      break;
    case AgentProvider::ANTIGRAVITY:
      command.emplace_back("--prompt-interactive");
      break;
  }
}

bool is_safe_inline_prompt(std::string_view const prompt) {
  if (prompt.size() > MAX_INLINE_AGENT_PROMPT_BYTES) {
    return false;
  }
  return std::ranges::all_of(
      prompt, [](unsigned char const byte) { return byte >= 0x20U && byte != 0x7fU; });
}

}  // namespace

std::vector<std::string> agent_launch_command(AgentProvider const provider,
                                              AgentProviderCommands const& commands) {
  std::vector<std::string> command;
  switch (provider) {
    case AgentProvider::CODEX:
      command = commands.codex;
      break;
    case AgentProvider::CLAUDE_CODE:
      command = commands.claude_code;
      break;
    case AgentProvider::ANTIGRAVITY:
      command = commands.antigravity;
      break;
  }
  if (command.empty() || command.front().empty()) {
    throw std::invalid_argument("agent provider command must not be empty");
  }
  return command;
}

std::vector<std::string> attach_agent_initial_prompt(
    std::vector<std::string> instrumented_command, AgentProvider const provider,
    std::string_view const initial_prompt,
    std::optional<std::filesystem::path> const& prompt_directory) {
  if (initial_prompt.empty()) {
    return instrumented_command;
  }
  if (instrumented_command.empty()) {
    throw std::invalid_argument("agent command must not be empty");
  }

  if (is_safe_inline_prompt(initial_prompt)) {
    append_prompt_flag(instrumented_command, provider);
    instrumented_command.emplace_back(initial_prompt);
    return instrumented_command;
  }

  std::filesystem::path const dir =
      prompt_directory.has_value() ? *prompt_directory : default_prompt_directory();
  std::filesystem::path const prompt_file = write_private_prompt_file(dir, initial_prompt);

  if (initial_prompt.size() > MAX_EXECVE_AGENT_PROMPT_BYTES) {
    // Exceeds Linux MAX_ARG_STRLEN safety margin (128 KiB): keep the 0600 file on disk and
    // instruct the agent to read it rather than risking E2BIG.
    append_prompt_flag(instrumented_command, provider);
    instrumented_command.push_back("Read and respond to the full quoted prompt stored in: " +
                                   prompt_file.string());
    return instrumented_command;
  }

  append_prompt_flag(instrumented_command, provider);
  std::vector<std::string> wrapped{
      "sh",
      "-c",
      R"(p=$(cat "$1"; printf x); rm -f "$1"; p=${p%x}; shift; exec "$@" "$p")",
      "_",
      prompt_file.string(),
  };
  wrapped.insert(wrapped.end(), std::make_move_iterator(instrumented_command.begin()),
                 std::make_move_iterator(instrumented_command.end()));
  return wrapped;
}

std::optional<std::vector<std::string>> agent_resume_command(
    AgentSession const& session, AgentProviderCommands const& commands) {
  if (!session.provider_session_id.has_value()) {
    return std::nullopt;
  }
  std::vector<std::string> command = agent_launch_command(session.provider, commands);
  switch (session.provider) {
    case AgentProvider::CODEX:
      command.emplace_back("resume");
      break;
    case AgentProvider::CLAUDE_CODE:
    case AgentProvider::ANTIGRAVITY:
      command.emplace_back("--resume");
      break;
  }
  command.push_back(session.provider_session_id->value());
  return command;
}

std::size_t cleanup_stale_prompt_files(
    std::chrono::seconds const max_age,
    std::optional<std::filesystem::path> const& prompt_directory) {
  std::filesystem::path const dir =
      prompt_directory.has_value() ? *prompt_directory : default_prompt_directory();
  if (!base::is_user_owned_directory(dir)) {
    return 0U;
  }
  std::time_t const now = std::time(nullptr);
  std::size_t removed = 0U;
  std::error_code iter_error;
  for (std::filesystem::directory_entry const& entry :
       std::filesystem::directory_iterator(dir, iter_error)) {
    if (iter_error != std::error_code{}) {
      break;
    }
    std::string const filename = entry.path().filename().string();
    if (!filename.starts_with(PROMPT_FILE_PREFIX)) {
      continue;
    }
    struct stat info{};
    if (::lstat(entry.path().c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_uid != ::getuid()) {
      continue;
    }
    std::int64_t const age_seconds =
        static_cast<std::int64_t>(now) - static_cast<std::int64_t>(info.st_mtime);
    if (age_seconds >= max_age.count()) {
      std::error_code remove_error;
      if (std::filesystem::remove(entry.path(), remove_error) &&
          remove_error == std::error_code{}) {
        ++removed;
      }
    }
  }
  return removed;
}

void cleanup_prompt_file_from_command(std::vector<std::string> const& command) {
  if (command.size() >= 5U && command[0] == "sh" && command[1] == "-c" && command[3] == "_") {
    std::filesystem::path const path(command[4]);
    if (path.filename().string().starts_with(PROMPT_FILE_PREFIX)) {
      std::error_code remove_error;
      std::filesystem::remove(path, remove_error);
    }
    return;
  }
  if (!command.empty()) {
    constexpr std::string_view REF_PREFIX =
        "Read and respond to the full quoted prompt stored in: ";
    std::string_view const last = command.back();
    if (last.starts_with(REF_PREFIX)) {
      std::filesystem::path const path(last.substr(REF_PREFIX.size()));
      if (path.filename().string().starts_with(PROMPT_FILE_PREFIX)) {
        std::error_code remove_error;
        std::filesystem::remove(path, remove_error);
      }
    }
  }
}

}  // namespace moe::parent
