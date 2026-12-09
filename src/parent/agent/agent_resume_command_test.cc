#include "src/parent/agent/agent_resume_command.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace moe::parent {
namespace {

AgentSession make_session(AgentProvider const provider,
                          std::optional<ProviderSessionId> provider_session_id) {
  std::optional<PaneId> const pane_id = PaneId::from_value(1);
  if (!pane_id.has_value()) {
    throw std::invalid_argument("invalid pane id");
  }
  return AgentSession{
      .id = AgentSessionId("s1"),
      .provider = provider,
      .provider_session_id = std::move(provider_session_id),
      .location =
          AgentSessionLocation{
              .tray_key = "anonymous:1",
              .tray_label = "tray 1",
              .workspace_path = std::filesystem::path("/repo"),
              .pane_id = *pane_id,
          },
      .state = AgentSessionState::ARCHIVED,
      .needs_action_reason = std::nullopt,
      .archive_reason = AgentArchiveReason::EXPLICIT,
      .resume_failure_reason = std::nullopt,
      .state_entered_at = AgentSessionTimestamp(10),
      .last_activity_at = AgentSessionTimestamp(10),
  };
}

TEST(AgentResumeCommandTest, BuildsNativeResumeCommandsForAllThreeProviders) {
  AgentProviderCommands const commands{
      .codex = {"/bin/codex"},
      .claude_code = {"/bin/claude"},
      .antigravity = {"/bin/agy"},
  };

  EXPECT_EQ(agent_resume_command(make_session(AgentProvider::CODEX, ProviderSessionId("thr-1")),
                                 commands),
            (std::vector<std::string>{"/bin/codex", "resume", "thr-1"}));
  EXPECT_EQ(agent_resume_command(
                make_session(AgentProvider::CLAUDE_CODE, ProviderSessionId("cls-2")), commands),
            (std::vector<std::string>{"/bin/claude", "--resume", "cls-2"}));
  EXPECT_EQ(agent_resume_command(
                make_session(AgentProvider::ANTIGRAVITY, ProviderSessionId("conv-3")), commands),
            (std::vector<std::string>{"/bin/agy", "--resume", "conv-3"}));
  EXPECT_EQ(agent_resume_command(make_session(AgentProvider::ANTIGRAVITY, std::nullopt), commands),
            std::nullopt);
}

TEST(AgentResumeCommandTest, DefaultsAntigravityToRemoteControlForLaunchAndResume) {
  AgentProviderCommands const defaults{};

  EXPECT_EQ(agent_launch_command(AgentProvider::ANTIGRAVITY, defaults),
            (std::vector<std::string>{"agy", "--remote-control"}));
  EXPECT_EQ(agent_resume_command(
                make_session(AgentProvider::ANTIGRAVITY, ProviderSessionId("conv-4")), defaults),
            (std::vector<std::string>{"agy", "--remote-control", "--resume", "conv-4"}));
}

}  // namespace
}  // namespace moe::parent
