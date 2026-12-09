#include "src/parent/agent/agent_resume_command.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace moe::parent {
namespace {

constexpr mode_t PROMPT_DIR_MODE = 0700;
constexpr mode_t PROMPT_FILE_MODE = 0600;

bool has_non_empty_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

std::filesystem::path default_prompt_directory() {
  std::filesystem::path base;
  if (char const* const runtime_dir = std::getenv("XDG_RUNTIME_DIR");
      has_non_empty_env(runtime_dir)) {
    base = runtime_dir;
  } else {
    std::error_code error;
    base = std::filesystem::temp_directory_path(error);
    if (error != std::error_code{} || base.empty()) {
      base = "/tmp";
    }
  }
  return base / ("moe-prompts-" + std::to_string(::getuid()));
}

std::filesystem::path write_private_prompt_file(std::filesystem::path const& directory,
                                                std::string_view bytes) {
  std::filesystem::create_directories(directory);
  static_cast<void>(::chmod(directory.c_str(), PROMPT_DIR_MODE));
  std::string temp_template = (directory / "prompt-XXXXXX").string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw std::runtime_error(std::string("failed to create prompt file: ") + std::strerror(errno));
  }
  if (::fchmod(fd, PROMPT_FILE_MODE) != 0) {
    int const saved = errno;
    ::close(fd);
    std::error_code remove_error;
    std::filesystem::remove(temp_template, remove_error);
    throw std::runtime_error(std::string("failed to chmod prompt file: ") + std::strerror(saved));
  }
  while (!bytes.empty()) {
    ssize_t const written = ::write(fd, bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      int const saved = errno;
      ::close(fd);
      std::error_code remove_error;
      std::filesystem::remove(temp_template, remove_error);
      throw std::runtime_error(std::string("failed to write prompt file: ") + std::strerror(saved));
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
  ::close(fd);
  return {temp_template};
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
      "sh", "-c", R"(p=$(cat "$1"); rm -f "$1"; shift; exec "$@" "$p")", "_", prompt_file.string(),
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

}  // namespace moe::parent
