#include "src/parent/agent/agent_resume_command.h"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace moe::parent {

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
