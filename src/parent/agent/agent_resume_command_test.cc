#include "src/parent/agent/agent_resume_command.h"

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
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

TEST(AgentResumeCommandTest, DefaultsAntigravityCommandForLaunchAndResume) {
  AgentProviderCommands const defaults{};

  EXPECT_EQ(agent_launch_command(AgentProvider::ANTIGRAVITY, defaults),
            (std::vector<std::string>{"agy"}));
  EXPECT_EQ(agent_resume_command(
                make_session(AgentProvider::ANTIGRAVITY, ProviderSessionId("conv-4")), defaults),
            (std::vector<std::string>{"agy", "--resume", "conv-4"}));
}

TEST(AgentResumeCommandTest, AttachesInlineTempFileAndLargeReferencePromptsSafely) {
  std::filesystem::path const temp_dir =
      std::filesystem::temp_directory_path() / "moe_agent_prompt_test";
  std::filesystem::remove_all(temp_dir);

  // Short single-line prompt stays inline.
  std::vector<std::string> const inline_cmd =
      attach_agent_initial_prompt({"codex"}, AgentProvider::CODEX, "explain this", temp_dir);
  EXPECT_EQ(inline_cmd, (std::vector<std::string>{"codex", "--", "explain this"}));

  std::vector<std::string> const agy_inline =
      attach_agent_initial_prompt({"agy"}, AgentProvider::ANTIGRAVITY, "explain this", temp_dir);
  EXPECT_EQ(agy_inline, (std::vector<std::string>{"agy", "--prompt-interactive", "explain this"}));

  // Multi-line prompt uses a private 0600 temp file read via sh.
  std::vector<std::string> const multiline_cmd = attach_agent_initial_prompt(
      {"claude"}, AgentProvider::CLAUDE_CODE, "```\nline 1\nline 2\n```\nwhy?", temp_dir);
  ASSERT_GE(multiline_cmd.size(), 7U);
  EXPECT_EQ(multiline_cmd[0], "sh");
  EXPECT_EQ(multiline_cmd[1], "-c");
  EXPECT_TRUE(std::filesystem::exists(multiline_cmd[4]));
  EXPECT_EQ(multiline_cmd[5], "claude");
  EXPECT_EQ(multiline_cmd[6], "--");

  // Giant prompt (> 120 KiB) passes a reference path instead of exceeding MAX_ARG_STRLEN.
  std::string const giant(MAX_EXECVE_AGENT_PROMPT_BYTES + 1024U, 'a');
  std::vector<std::string> const giant_cmd =
      attach_agent_initial_prompt({"codex"}, AgentProvider::CODEX, giant, temp_dir);
  ASSERT_EQ(giant_cmd.size(), 3U);
  EXPECT_EQ(giant_cmd[0], "codex");
  EXPECT_EQ(giant_cmd[1], "--");
  EXPECT_NE(giant_cmd[2].find(temp_dir.string()), std::string::npos);

  // Rolling back a failed launch removes its temporary prompt file cleanly.
  cleanup_prompt_file_from_command(multiline_cmd);
  EXPECT_FALSE(std::filesystem::exists(multiline_cmd[4]));
  cleanup_prompt_file_from_command(giant_cmd);

  // Stale prompt file GC removes aged prompt-* files while leaving unrelated files alone.
  std::vector<std::string> const leftover =
      attach_agent_initial_prompt({"claude"}, AgentProvider::CLAUDE_CODE, "line1\nline2", temp_dir);
  ASSERT_GE(leftover.size(), 5U);
  ASSERT_TRUE(std::filesystem::exists(leftover[4]));
  EXPECT_EQ(cleanup_stale_prompt_files(std::chrono::seconds(3600), temp_dir), 0U);
  EXPECT_TRUE(std::filesystem::exists(leftover[4]));
  EXPECT_EQ(cleanup_stale_prompt_files(std::chrono::seconds(0), temp_dir), 1U);
  EXPECT_FALSE(std::filesystem::exists(leftover[4]));

  // Prompt-file wrapper must preserve trailing newlines byte-for-byte.
  std::string const exact_prompt = "Line 1\nLine 2\n\n";
  std::vector<std::string> const exec_cmd = attach_agent_initial_prompt(
      {"/bin/sh", "-c", R"(printf '%s' "$2")", "_"}, AgentProvider::CODEX, exact_prompt, temp_dir);
  ASSERT_GE(exec_cmd.size(), 5U);
  std::array<int, 2> pipe_fds{-1, -1};
  ASSERT_EQ(::pipe(pipe_fds.data()), 0);
  pid_t const child = ::fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    ::close(pipe_fds[0]);
    ::dup2(pipe_fds[1], STDOUT_FILENO);
    ::close(pipe_fds[1]);
    std::vector<char*> argv;
    argv.reserve(exec_cmd.size() + 1U);
    for (std::string const& arg : exec_cmd) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    ::execvp(argv[0], argv.data());
    _exit(127);
  }
  ::close(pipe_fds[1]);
  std::string captured;
  std::array<char, 256> buf{};
  for (ssize_t count = ::read(pipe_fds[0], buf.data(), buf.size()); count > 0;
       count = ::read(pipe_fds[0], buf.data(), buf.size())) {
    captured.append(buf.data(), static_cast<std::size_t>(count));
  }
  ::close(pipe_fds[0]);
  int wait_status = 0;
  ASSERT_EQ(::waitpid(child, &wait_status, 0), child);
  EXPECT_EQ(captured, exact_prompt);
  EXPECT_FALSE(std::filesystem::exists(exec_cmd[4]));

  std::filesystem::remove_all(temp_dir);
}

}  // namespace
}  // namespace moe::parent
