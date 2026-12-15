#include "src/parent/agent/agent_provider_event_channel.h"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "google/protobuf/json/json.h"
#include "google/protobuf/struct.pb.h"
#include "src/parent/agent/agent_provider_event_forwarder.h"
#include "src/parent/agent/agent_provider_event_router.h"
#include "src/parent/agent/agent_repo_permissions.h"
#include "src/parent/test/support/environment_guard.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

PaneId pane(PaneId::Value const value) {
  std::optional<PaneId> const id = PaneId::from_value(value);
  if (!id.has_value()) {
    throw std::invalid_argument("invalid pane id");
  }
  return *id;
}

TEST(AgentProviderEventChannelTest, ForwarderIsObservationalWhenSocketUnsetOrMissing) {
  test_support::EnvironmentGuard const socket_guard("MOE_AGENT_EVENT_SOCKET");
  static_cast<void>(::unsetenv("MOE_AGENT_EVENT_SOCKET"));
  std::istringstream input(R"({"hook_event_name":"Stop","session_id":"s1"})");
  std::ostringstream output;
  EXPECT_EQ(run_agent_provider_event_forwarder(input, output), 0);
  EXPECT_EQ(output.str(), "{}\n");

  static_cast<void>(::setenv("MOE_AGENT_EVENT_SOCKET", "/nonexistent/moe-test.sock", 1));
  std::istringstream input2(R"({"hook_event_name":"Stop","session_id":"s1"})");
  std::ostringstream output2;
  EXPECT_EQ(run_agent_provider_event_forwarder(input2, output2), 0);
  EXPECT_EQ(output2.str(), "{}\n");
}

TEST(AgentProviderEventChannelTest, TransfersAndRoutesEventsOverUnixSocketIncludingAdoption) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-socket";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent", temp_dir);
  ASSERT_TRUE(std::filesystem::exists(channel->socket_path()));

  // Verify instrumentation includes socket path, forwarder path, and provider-specific hook flags.
  std::vector<std::string> const codex_cmd =
      channel->instrument_command(AgentCommandInstrumentation{
          .command = {"codex"},
          .launch_id = AgentSessionId("launch-1"),
          .provider = AgentProvider::CODEX,
          .tray_key = "anonymous:1",
          .pane_id = pane(1),
      });
  EXPECT_EQ(codex_cmd.front(), "env");
  EXPECT_NE(std::ranges::find(codex_cmd, "MOE_AGENT_HOOK_FORWARDER=/usr/bin/workspace_parent"),
            codex_cmd.end());
  EXPECT_NE(std::ranges::find(codex_cmd, "--dangerously-bypass-hook-trust"), codex_cmd.end());
  EXPECT_TRUE(std::ranges::any_of(
      codex_cmd, [](std::string_view const arg) { return arg.starts_with("hooks.Stop="); }));
  EXPECT_FALSE(std::ranges::any_of(codex_cmd, [](std::string_view const arg) {
    return arg.starts_with("hooks.StopFailure=") || arg.starts_with("hooks.Elicitation=");
  }));
  EXPECT_NE(channel->codex_hooks_json().find("\"PermissionRequest\""), std::string::npos);
  EXPECT_NE(channel->codex_hooks_json().find("MOE_AGENT_HOOK_FORWARDER"), std::string::npos);

  // External Codex hooks mode omits --dangerously-bypass-hook-trust and inline -c hooks.* flags.
  {
    test_support::EnvironmentGuard const external_guard("MOE_CODEX_USE_EXTERNAL_HOOKS");
    static_cast<void>(::unsetenv("MOE_CODEX_USE_EXTERNAL_HOOKS"));
    EXPECT_EQ(configured_codex_hook_injection_mode(), CodexHookInjectionMode::INLINE_CONFIG);

    static_cast<void>(::setenv("MOE_CODEX_USE_EXTERNAL_HOOKS", "1", 1));
    EXPECT_EQ(configured_codex_hook_injection_mode(), CodexHookInjectionMode::EXTERNAL_HOOKS);
    std::unique_ptr<AgentProviderEventChannel> const external_channel =
        AgentProviderEventChannel::start("/usr/bin/workspace_parent", temp_dir);
    std::vector<std::string> const external_codex_cmd =
        external_channel->instrument_command(AgentCommandInstrumentation{
            .command = {"codex", "resume", "cx-1"},
            .launch_id = AgentSessionId("launch-ext"),
            .provider = AgentProvider::CODEX,
            .tray_key = "anonymous:1",
            .pane_id = pane(1),
        });
    EXPECT_EQ(external_codex_cmd.front(), "env");
    EXPECT_NE(
        std::ranges::find(external_codex_cmd, "MOE_AGENT_HOOK_FORWARDER=/usr/bin/workspace_parent"),
        external_codex_cmd.end());
    EXPECT_EQ(std::ranges::find(external_codex_cmd, "--dangerously-bypass-hook-trust"),
              external_codex_cmd.end());
    EXPECT_FALSE(std::ranges::any_of(external_codex_cmd, [](std::string_view const arg) {
      return arg == "-c" || arg.starts_with("hooks.");
    }));
    ASSERT_GE(external_codex_cmd.size(), 3U);
    EXPECT_EQ(external_codex_cmd[external_codex_cmd.size() - 3U], "codex");
    EXPECT_EQ(external_codex_cmd[external_codex_cmd.size() - 2U], "resume");
    EXPECT_EQ(external_codex_cmd[external_codex_cmd.size() - 1U], "cx-1");
  }

  std::vector<std::string> const agy_cmd = channel->instrument_command(AgentCommandInstrumentation{
      .command = {"agy"},
      .launch_id = AgentSessionId("launch-2"),
      .provider = AgentProvider::ANTIGRAVITY,
      .tray_key = "anonymous:1",
      .pane_id = pane(2),
  });
  EXPECT_NE(std::ranges::find(agy_cmd, "MOE_AGENT_PROVIDER=antigravity"), agy_cmd.end());
  EXPECT_NE(std::ranges::find(agy_cmd, "AGY_CLI_OSC7501=on"), agy_cmd.end());
  EXPECT_NE(channel->antigravity_hooks_json().find("PreInvocation"), std::string::npos);

  // Send a forwarded Antigravity event for a manually started session (no launch ID) and verify
  // adoption.
  {
    test_support::EnvironmentGuard const sock("MOE_AGENT_EVENT_SOCKET");
    test_support::EnvironmentGuard const launch("MOE_AGENT_LAUNCH_ID");
    test_support::EnvironmentGuard const provider("MOE_AGENT_PROVIDER");
    test_support::EnvironmentGuard const tray("MOE_TRAY_KEY");
    test_support::EnvironmentGuard const pane_env("MOE_PANE_ID");
    static_cast<void>(::setenv("MOE_AGENT_EVENT_SOCKET", channel->socket_path().c_str(), 1));
    static_cast<void>(::unsetenv("MOE_AGENT_LAUNCH_ID"));
    static_cast<void>(::setenv("MOE_AGENT_PROVIDER", "antigravity", 1));
    static_cast<void>(::setenv("MOE_TRAY_KEY", "anonymous:1", 1));
    static_cast<void>(::setenv("MOE_PANE_ID", "2", 1));

    std::istringstream input(
        R"({"conversationId":"conv-manual-1","hookEventName":"Stop","terminationReason":"NO_TOOL_CALL","fullyIdle":true})");
    std::ostringstream output;
    EXPECT_EQ(run_agent_provider_event_forwarder(input, output), 0);
    EXPECT_EQ(output.str(), "{}\n");
  }

  std::vector<std::string> const messages = channel->read_messages();
  ASSERT_EQ(messages.size(), 1U);

  AgentSessionRegistry registry;
  AgentProviderEventRouteResult const routed = route_forwarded_provider_event(
      registry, messages.front(),
      AgentProviderEventRouteContext{
          .received_at = AgentSessionTimestamp(500),
          .is_pane_visible = [](std::string_view, PaneId) { return false; },
          .resolve_pane_location =
              [](std::string_view const tray_key, PaneId const pane_id) {
                return AgentSessionLocation{
                    .tray_key = std::string(tray_key),
                    .tray_label = "tray 1",
                    .workspace_path = std::filesystem::path("/repo"),
                    .pane_id = pane_id,
                };
              },
          .allocate_session_id = []() { return AgentSessionId("adopted-1"); },
      });

  EXPECT_TRUE(routed.state_changed);
  EXPECT_EQ(routed.session_id, AgentSessionId("adopted-1"));
  AgentSession const* const adopted = registry.find(AgentSessionId("adopted-1"));
  ASSERT_NE(adopted, nullptr);
  EXPECT_EQ(adopted->provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(adopted->provider_session_id, ProviderSessionId("conv-manual-1"));
  EXPECT_EQ(adopted->state, AgentSessionState::UNREAD_FINISHED);
}

TEST(AgentProviderEventChannelTest, IgnoresSubagentLifecycleTransitionsAndSeparatesActivity) {
  AgentSessionRegistry registry;
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("launch-top"),
          .provider = AgentProvider::ANTIGRAVITY,
          .provider_session_id = std::nullopt,
          .location =
              AgentSessionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "tray 1",
                  .workspace_path = std::filesystem::path("/repo"),
                  .pane_id = pane(1),
              },
      },
      AgentSessionTimestamp(100));

  AgentProviderEventRouteContext ctx{
      .received_at = AgentSessionTimestamp(200),
      .is_pane_visible = [](std::string_view, PaneId) { return false; },
      .resolve_pane_location =
          [](std::string_view const tray_key, PaneId const pane_id) {
            return AgentSessionLocation{
                .tray_key = std::string(tray_key),
                .tray_label = "tray 2",
                .workspace_path = std::filesystem::path("/repo"),
                .pane_id = pane_id,
            };
          },
      .allocate_session_id = []() { return AgentSessionId("unused"); },
  };

  // First event binds top-level conversation ID, captures prompt snippet, and starts a working
  // turn.
  AgentProviderEventRouteResult const bind = route_forwarded_provider_event(
      registry,
      R"({"launchId":"launch-top","provider":"antigravity","payload":"{\"conversationId\":\"conv-top\",\"hookEventName\":\"PreInvocation\",\"lastUserInput\":\"Implement queue snippet\"}"})",
      ctx);
  EXPECT_TRUE(bind.state_changed);
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->provider_session_id,
            ProviderSessionId("conv-top"));
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->prompt_snippet, "Implement queue snippet");
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->state, AgentSessionState::WORKING);

  // Activity-only PostInvocation with identical lastUserInput keeps state_changed=false while
  // updating last_activity_at.
  ctx.received_at = AgentSessionTimestamp(250);
  AgentProviderEventRouteResult const activity = route_forwarded_provider_event(
      registry,
      R"({"launchId":"launch-top","provider":"antigravity","payload":"{\"conversationId\":\"conv-top\",\"hookEventName\":\"PostInvocation\",\"lastUserInput\":\"Implement queue snippet\"}"})",
      ctx);
  EXPECT_FALSE(activity.state_changed);
  EXPECT_TRUE(activity.activity_updated);
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->last_activity_at,
            AgentSessionTimestamp(250));

  // Subagent Stop inheriting MOE_AGENT_LAUNCH_ID must NOT overwrite provider_session_id or end
  // top-level WORKING state.
  ctx.received_at = AgentSessionTimestamp(300);
  AgentProviderEventRouteResult const subagent = route_forwarded_provider_event(
      registry,
      R"({"launchId":"launch-top","provider":"antigravity","payload":"{\"conversationId\":\"conv-subagent\",\"hookEventName\":\"Stop\",\"terminationReason\":\"NO_TOOL_CALL\",\"fullyIdle\":true}"})",
      ctx);
  EXPECT_FALSE(subagent.state_changed);
  EXPECT_TRUE(subagent.activity_updated);
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->provider_session_id,
            ProviderSessionId("conv-top"));
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->state, AgentSessionState::WORKING);

  // Manual resume of conv-top in a different pane relocates the session there.
  ctx.received_at = AgentSessionTimestamp(400);
  AgentProviderEventRouteResult const relocated = route_forwarded_provider_event(
      registry,
      R"({"provider":"antigravity","trayKey":"anonymous:2","paneId":7,"payload":"{\"conversationId\":\"conv-top\",\"hookEventName\":\"PreInvocation\"}"})",
      ctx);
  EXPECT_TRUE(relocated.state_changed);
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->location.tray_key, "anonymous:2");
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->location.pane_id, pane(7));

  // Manual CLI resume of an archived session revives it immediately on SessionStart.
  ASSERT_TRUE(registry.archive(AgentSessionId("launch-top"), AgentArchiveReason::EXPLICIT,
                               AgentSessionTimestamp(450)));
  ASSERT_EQ(registry.find(AgentSessionId("launch-top"))->state, AgentSessionState::ARCHIVED);
  ctx.received_at = AgentSessionTimestamp(500);
  AgentProviderEventRouteResult const revived = route_forwarded_provider_event(
      registry,
      R"({"provider":"antigravity","trayKey":"anonymous:2","paneId":9,"payload":"{\"conversationId\":\"conv-top\",\"hookEventName\":\"SessionStart\"}"})",
      ctx);
  EXPECT_TRUE(revived.state_changed);
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(registry.find(AgentSessionId("launch-top"))->location.pane_id, pane(9));
}

TEST(AgentProviderEventChannelTest, LateEventsFromDeletedTrayDoNotReviveArchivedSessions) {
  AgentSessionRegistry registry;
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("launch-wt"),
          .provider = AgentProvider::CLAUDE_CODE,
          .provider_session_id = ProviderSessionId("claude-wt-1"),
          .location =
              AgentSessionLocation{
                  .tray_key = "worktree:/repo/topic",
                  .tray_label = "worktree /repo/topic",
                  .workspace_path = std::filesystem::path("/repo/topic"),
                  .pane_id = pane(4),
              },
      },
      AgentSessionTimestamp(100));
  ASSERT_EQ(registry.archive_tray_sessions("worktree:/repo/topic", AgentSessionTimestamp(200)), 1U);
  ASSERT_EQ(registry.find(AgentSessionId("launch-wt"))->state, AgentSessionState::ARCHIVED);

  // Deleted tray/pane resolves to std::nullopt.
  AgentProviderEventRouteContext dead_pane_ctx{
      .received_at = AgentSessionTimestamp(250),
      .is_pane_visible = [](std::string_view, PaneId) { return false; },
      .resolve_pane_location = [](std::string_view, PaneId) -> std::optional<AgentSessionLocation> {
        return std::nullopt;
      },
      .allocate_session_id = []() { return AgentSessionId("unused"); },
  };

  // Late UserPromptSubmit with launchId must not revive the archived session.
  AgentProviderEventRouteResult const late_turn_with_launch = route_forwarded_provider_event(
      registry,
      R"({"launchId":"launch-wt","provider":"claude","trayKey":"worktree:/repo/topic","paneId":4,"payload":"{\"session_id\":\"claude-wt-1\",\"hook_event_name\":\"UserPromptSubmit\",\"prompt\":\"stale\"}"})",
      dead_pane_ctx);
  EXPECT_FALSE(late_turn_with_launch.state_changed);
  EXPECT_EQ(registry.find(AgentSessionId("launch-wt"))->state, AgentSessionState::ARCHIVED);

  // Late SessionEnd / Stop / UserPromptSubmit matched by provider session ID from the deleted pane
  // must not revive the archived session either.
  for (
      std::string_view const payload : {
          R"({"provider":"claude","trayKey":"worktree:/repo/topic","paneId":4,"payload":"{\"session_id\":\"claude-wt-1\",\"hook_event_name\":\"SessionEnd\"}"})",
          R"({"provider":"claude","trayKey":"worktree:/repo/topic","paneId":4,"payload":"{\"session_id\":\"claude-wt-1\",\"hook_event_name\":\"Stop\"}"})",
          R"({"provider":"claude","trayKey":"worktree:/repo/topic","paneId":4,"payload":"{\"session_id\":\"claude-wt-1\",\"hook_event_name\":\"UserPromptSubmit\"}"})",
      }) {
    AgentProviderEventRouteResult const late =
        route_forwarded_provider_event(registry, payload, dead_pane_ctx);
    EXPECT_FALSE(late.state_changed);
    EXPECT_EQ(registry.find(AgentSessionId("launch-wt"))->state, AgentSessionState::ARCHIVED);
  }

  // Even from a still-live pane (e.g. explicit archive on a single-pane tray), SessionEnd must not
  // revive an archived session back into CLOSED.
  AgentProviderEventRouteContext live_pane_ctx = dead_pane_ctx;
  live_pane_ctx.resolve_pane_location = [](std::string_view const tray_key, PaneId const pane_id) {
    return AgentSessionLocation{
        .tray_key = std::string(tray_key),
        .tray_label = "tray 1",
        .workspace_path = std::filesystem::path("/repo"),
        .pane_id = pane_id,
    };
  };
  AgentProviderEventRouteResult const live_session_end = route_forwarded_provider_event(
      registry,
      R"({"provider":"claude","trayKey":"anonymous:1","paneId":1,"payload":"{\"session_id\":\"claude-wt-1\",\"hook_event_name\":\"SessionEnd\"}"})",
      live_pane_ctx);
  EXPECT_FALSE(live_session_end.state_changed);
  EXPECT_EQ(registry.find(AgentSessionId("launch-wt"))->state, AgentSessionState::ARCHIVED);
}

TEST(AgentProviderEventChannelTest, BuildsCliAgentExecCommandsSafely) {
  std::filesystem::path const forwarder("/usr/bin/workspace_parent");

  // Claude injects --settings unless user already supplied --settings or info/subcommand flags.
  std::vector<std::string> const claude_default =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CLAUDE_CODE,
          .configured_command = {"claude"},
          .user_args = {"--resume", "cl-1"},
          .event_forwarder_executable = forwarder,
      });
  ASSERT_GE(claude_default.size(), 5U);
  EXPECT_EQ(claude_default[0], "claude");
  EXPECT_EQ(claude_default[1], "--settings");
  EXPECT_NE(claude_default[2].find("--forward-agent-hook-event"), std::string::npos);
  EXPECT_EQ(claude_default[3], "--resume");
  EXPECT_EQ(claude_default[4], "cl-1");

  std::vector<std::string> const claude_user_settings =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CLAUDE_CODE,
          .configured_command = {"claude"},
          .user_args = {"--settings", "/tmp/custom.json"},
          .event_forwarder_executable = forwarder,
      });
  EXPECT_EQ(claude_user_settings,
            (std::vector<std::string>{"claude", "--settings", "/tmp/custom.json"}));

  std::vector<std::string> const claude_version =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CLAUDE_CODE,
          .configured_command = {"claude"},
          .user_args = {"--version"},
          .event_forwarder_executable = forwarder,
      });
  EXPECT_EQ(claude_version, (std::vector<std::string>{"claude", "--version"}));

  // Codex inline mode injects -c hooks.*; external hooks mode passes args cleanly.
  std::vector<std::string> const codex_inline =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CODEX,
          .configured_command = {"codex"},
          .user_args = {"resume", "cx-1"},
          .event_forwarder_executable = forwarder,
          .codex_hook_mode = CodexHookInjectionMode::INLINE_CONFIG,
      });
  EXPECT_NE(std::ranges::find(codex_inline, "--dangerously-bypass-hook-trust"), codex_inline.end());
  EXPECT_EQ(codex_inline[codex_inline.size() - 2U], "resume");
  EXPECT_EQ(codex_inline.back(), "cx-1");

  std::vector<std::string> const codex_external =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CODEX,
          .configured_command = {"codex"},
          .user_args = {"resume", "cx-1"},
          .event_forwarder_executable = forwarder,
          .codex_hook_mode = CodexHookInjectionMode::EXTERNAL_HOOKS,
      });
  EXPECT_EQ(codex_external, (std::vector<std::string>{"codex", "resume", "cx-1"}));

  std::vector<std::string> const codex_login =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CODEX,
          .configured_command = {"codex"},
          .user_args = {"login"},
          .event_forwarder_executable = forwarder,
          .codex_hook_mode = CodexHookInjectionMode::INLINE_CONFIG,
      });
  EXPECT_EQ(codex_login, (std::vector<std::string>{"codex", "login"}));

  // Antigravity forwards user flags directly and drops configured flags on --help.
  std::vector<std::string> const agy_default =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::ANTIGRAVITY,
          .configured_command = {"agy"},
          .user_args = {"--resume", "conv-1"},
          .event_forwarder_executable = forwarder,
      });
  EXPECT_EQ(agy_default, (std::vector<std::string>{"agy", "--resume", "conv-1"}));

  std::vector<std::string> const agy_help = build_cli_agent_exec_command(CliAgentExecCommandRequest{
      .provider = AgentProvider::ANTIGRAVITY,
      .configured_command = {"agy", "--mode", "auto"},
      .user_args = {"--help"},
      .event_forwarder_executable = forwarder,
  });
  EXPECT_EQ(agy_help, (std::vector<std::string>{"agy", "--help"}));

  EXPECT_TRUE(should_register_cli_agent_launch(AgentProvider::CODEX, {}));
  EXPECT_TRUE(should_register_cli_agent_launch(AgentProvider::ANTIGRAVITY, {}));
  EXPECT_FALSE(should_register_cli_agent_launch(AgentProvider::CODEX, {"--version"}));
  EXPECT_FALSE(should_register_cli_agent_launch(AgentProvider::CODEX, {"login"}));
  EXPECT_FALSE(should_register_cli_agent_launch(AgentProvider::CODEX, {"resume", "cx-1"}));
  EXPECT_FALSE(should_register_cli_agent_launch(AgentProvider::CLAUDE_CODE, {"--resume", "cl-1"}));
  EXPECT_FALSE(should_register_cli_agent_launch(AgentProvider::ANTIGRAVITY, {"--continue"}));
  EXPECT_FALSE(
      should_register_cli_agent_launch(AgentProvider::ANTIGRAVITY, {"conversations", "list"}));
}

TEST(AgentProviderEventChannelTest, ScopesRepoWidePermissionsAcrossWorktreesForAllProviders) {
  std::filesystem::path const base =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-repo-wide-perms";
  std::filesystem::remove_all(base);

  std::filesystem::path const repo = base / "my-opiniated-editor";
  std::filesystem::path const wt_one = repo / "feat-one";
  std::filesystem::path const wt_two = repo / "feat-two";
  std::filesystem::path const std_repo = base / "standard-repo";
  std::filesystem::path const plain_dir = base / "plain-dir";
  std::filesystem::path const agy_projects_dir = base / "agy-projects";

  std::filesystem::create_directories(repo / ".bare" / "worktrees" / "feat-one");
  std::filesystem::create_directories(repo / ".bare" / "worktrees" / "feat-two");
  std::filesystem::create_directories(wt_one);
  std::filesystem::create_directories(wt_two);
  std::filesystem::create_directories(repo / ".claude");
  std::filesystem::create_directories(std_repo / ".git");
  std::filesystem::create_directories(plain_dir);

  auto write_file = [](std::filesystem::path const& path, std::string_view const content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    ASSERT_TRUE(out.good());
  };

  write_file(repo / ".git", "gitdir: ./.bare\n");
  write_file(repo / ".bare" / "worktrees" / "feat-one" / "commondir", "../..\n");
  write_file(repo / ".bare" / "worktrees" / "feat-two" / "commondir", "../..\n");
  write_file(wt_one / ".git", "gitdir: ../.bare/worktrees/feat-one\n");
  write_file(wt_two / ".git", "gitdir: ../.bare/worktrees/feat-two\n");
  write_file(repo / ".claude" / "settings.local.json",
             R"json({"permissions":{"allow":["Bash(git push origin *)"]}})json");
  write_file(std_repo / ".git" / "HEAD", "ref: refs/heads/main\n");

  std::filesystem::path const canonical_repo = std::filesystem::weakly_canonical(repo);
  std::filesystem::path const forwarder("/usr/bin/workspace_parent");
  std::unique_ptr<AgentProviderEventChannel> const inline_channel =
      AgentProviderEventChannel::start(forwarder, base / "sock-inline",
                                       CodexHookInjectionMode::INLINE_CONFIG);
  std::unique_ptr<AgentProviderEventChannel> const external_channel =
      AgentProviderEventChannel::start(forwarder, base / "sock-ext",
                                       CodexHookInjectionMode::EXTERNAL_HOOKS);

  // 1. Codex: injects -c project_root_markers=[".bare"] in both inline and external modes, on
  // launch and resume, and omits it for non-bare/non-git or explicit user override.
  std::vector<std::string> const codex_inline =
      inline_channel->instrument_command(AgentCommandInstrumentation{
          .command = {"codex"},
          .launch_id = AgentSessionId("cx-1"),
          .provider = AgentProvider::CODEX,
          .tray_key = "worktree:" + wt_one.string(),
          .pane_id = pane(1),
          .workspace_path = wt_one,
      });
  EXPECT_NE(std::ranges::find(codex_inline, "MOE_REPOSITORY_ROOT=" + canonical_repo.string()),
            codex_inline.end());
  EXPECT_NE(std::ranges::find(codex_inline, R"(project_root_markers=[".bare"])"),
            codex_inline.end());

  std::vector<std::string> const codex_external_resume =
      external_channel->instrument_command(AgentCommandInstrumentation{
          .command = {"codex", "resume", "cx-thread"},
          .launch_id = AgentSessionId("cx-2"),
          .provider = AgentProvider::CODEX,
          .tray_key = "worktree:" + wt_two.string(),
          .pane_id = pane(1),
          .workspace_path = wt_two,
      });
  EXPECT_EQ(std::ranges::find(codex_external_resume, "--dangerously-bypass-hook-trust"),
            codex_external_resume.end());
  auto const marker_it =
      std::ranges::find(codex_external_resume, R"(project_root_markers=[".bare"])");
  ASSERT_NE(marker_it, codex_external_resume.end());
  ASSERT_NE(marker_it, codex_external_resume.begin());
  EXPECT_EQ(*(marker_it - 1), "-c");
  EXPECT_EQ(codex_external_resume[codex_external_resume.size() - 2U], "resume");
  EXPECT_EQ(codex_external_resume.back(), "cx-thread");

  std::vector<std::string> const codex_cli_override =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CODEX,
          .configured_command = {"codex"},
          .user_args = {"-c", R"(project_root_markers=[".git"])"},
          .event_forwarder_executable = forwarder,
          .codex_hook_mode = CodexHookInjectionMode::EXTERNAL_HOOKS,
          .workspace_path = wt_one,
      });
  EXPECT_EQ(std::ranges::find(codex_cli_override, R"(project_root_markers=[".bare"])"),
            codex_cli_override.end());

  std::vector<std::string> const codex_std_repo =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CODEX,
          .configured_command = {"codex"},
          .user_args = {},
          .event_forwarder_executable = forwarder,
          .codex_hook_mode = CodexHookInjectionMode::EXTERNAL_HOOKS,
          .workspace_path = std_repo,
      });
  EXPECT_EQ(codex_std_repo, (std::vector<std::string>{"codex"}));

  // 2. Antigravity: both sibling worktrees share one deterministic --project ID and project JSON,
  // while resume/continue/explicit-project/subcommands skip --project.
  std::string const expected_project_id = antigravity_repo_project_id(canonical_repo);
  std::vector<std::string> const agy_wt_one =
      inline_channel->instrument_command(AgentCommandInstrumentation{
          .command = {"agy"},
          .launch_id = AgentSessionId("agy-1"),
          .provider = AgentProvider::ANTIGRAVITY,
          .tray_key = "worktree:" + wt_one.string(),
          .pane_id = pane(2),
          .workspace_path = wt_one,
          .antigravity_projects_dir = agy_projects_dir,
      });
  EXPECT_NE(std::ranges::find(agy_wt_one, "MOE_REPOSITORY_ROOT=" + canonical_repo.string()),
            agy_wt_one.end());
  ASSERT_GE(agy_wt_one.size(), 3U);
  EXPECT_EQ(agy_wt_one[agy_wt_one.size() - 3U], "agy");
  EXPECT_EQ(agy_wt_one[agy_wt_one.size() - 2U], "--project");
  EXPECT_EQ(agy_wt_one.back(), expected_project_id);
  EXPECT_TRUE(std::filesystem::is_regular_file(agy_projects_dir / (expected_project_id + ".json")));

  std::vector<std::string> const agy_wt_two_cli =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::ANTIGRAVITY,
          .configured_command = {"agy"},
          .user_args = {"--mode", "auto"},
          .event_forwarder_executable = forwarder,
          .workspace_path = wt_two,
          .antigravity_projects_dir = agy_projects_dir,
      });
  EXPECT_EQ(agy_wt_two_cli,
            (std::vector<std::string>{"agy", "--project", expected_project_id, "--mode", "auto"}));

  // Resume, explicit --project, --new-project, --remote-agent, non-git dir, and subcommands skip.
  for (std::vector<std::string> const& skip_args : {
           std::vector<std::string>{"--resume", "conv-1"},
           std::vector<std::string>{"-r", "conv-1"},
           std::vector<std::string>{"--continue"},
           std::vector<std::string>{"-c"},
           std::vector<std::string>{"--project", "custom-proj"},
           std::vector<std::string>{"--new-project"},
           std::vector<std::string>{"--remote-agent"},
           std::vector<std::string>{"conversations", "list"},
           std::vector<std::string>{"models"},
       }) {
    std::vector<std::string> const cmd = build_cli_agent_exec_command(CliAgentExecCommandRequest{
        .provider = AgentProvider::ANTIGRAVITY,
        .configured_command = {"agy"},
        .user_args = skip_args,
        .event_forwarder_executable = forwarder,
        .workspace_path = wt_one,
        .antigravity_projects_dir = agy_projects_dir,
    });
    std::vector<std::string> expected{"agy"};
    expected.insert(expected.end(), skip_args.begin(), skip_args.end());
    EXPECT_EQ(cmd, expected);
  }

  std::vector<std::string> const agy_plain_dir =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::ANTIGRAVITY,
          .configured_command = {"agy"},
          .user_args = {},
          .event_forwarder_executable = forwarder,
          .workspace_path = plain_dir,
          .antigravity_projects_dir = agy_projects_dir,
      });
  EXPECT_EQ(agy_plain_dir, (std::vector<std::string>{"agy"}));

  // 3. Claude Code: merges <repo_root>/.claude/settings.local.json permissions with MOE hooks.
  std::vector<std::string> const claude_wt =
      inline_channel->instrument_command(AgentCommandInstrumentation{
          .command = {"claude"},
          .launch_id = AgentSessionId("cl-1"),
          .provider = AgentProvider::CLAUDE_CODE,
          .tray_key = "worktree:" + wt_one.string(),
          .pane_id = pane(3),
          .workspace_path = wt_one,
      });
  auto const settings_flag = std::ranges::find(claude_wt, "--settings");
  ASSERT_NE(settings_flag, claude_wt.end());
  ASSERT_NE(settings_flag + 1, claude_wt.end());
  google::protobuf::Struct parsed_claude_settings;
  ASSERT_TRUE(
      google::protobuf::json::JsonStringToMessage(*(settings_flag + 1), &parsed_claude_settings)
          .ok());
  EXPECT_TRUE(parsed_claude_settings.fields().contains("hooks"));
  ASSERT_TRUE(parsed_claude_settings.fields().contains("permissions"));
  auto const& allow_list = parsed_claude_settings.fields()
                               .at("permissions")
                               .struct_value()
                               .fields()
                               .at("allow")
                               .list_value();
  ASSERT_EQ(allow_list.values_size(), 1);
  EXPECT_EQ(allow_list.values(0).string_value(), "Bash(git push origin *)");

  // CLI mode without forwarder still injects repo-wide permissions when user did not pass
  // --settings.
  std::vector<std::string> const claude_no_forwarder =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CLAUDE_CODE,
          .configured_command = {"claude"},
          .user_args = {},
          .event_forwarder_executable = {},
          .workspace_path = wt_two,
      });
  ASSERT_EQ(claude_no_forwarder.size(), 3U);
  EXPECT_EQ(claude_no_forwarder[0], "claude");
  EXPECT_EQ(claude_no_forwarder[1], "--settings");
  EXPECT_NE(claude_no_forwarder[2].find("Bash(git push origin *)"), std::string::npos);

  // Explicit user --settings always takes precedence without double injection.
  std::vector<std::string> const claude_explicit =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = AgentProvider::CLAUDE_CODE,
          .configured_command = {"claude"},
          .user_args = {"--settings", "/tmp/mine.json"},
          .event_forwarder_executable = forwarder,
          .workspace_path = wt_one,
      });
  EXPECT_EQ(claude_explicit, (std::vector<std::string>{"claude", "--settings", "/tmp/mine.json"}));
}

TEST(AgentProviderEventChannelTest, ForwarderEmitsVerifiedLaunchAckForValidHookOnly) {
  std::filesystem::path const base =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-verified-launch-ack";
  std::error_code ignored;
  std::filesystem::remove_all(base, ignored);
  std::filesystem::create_directories(base);
  std::filesystem::path const fifo_path = base / "launch.ack";
  ASSERT_EQ(::mkfifo(fifo_path.c_str(), 0600), 0);
  int const fifo_fd = ::open(fifo_path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
  ASSERT_GE(fifo_fd, 0);

  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent", base);
  ASSERT_NE(channel, nullptr);

  test_support::EnvironmentGuard const sock_guard("MOE_AGENT_EVENT_SOCKET");
  test_support::EnvironmentGuard const launch_guard("MOE_AGENT_LAUNCH_ID");
  test_support::EnvironmentGuard const provider_guard("MOE_AGENT_PROVIDER");
  test_support::EnvironmentGuard const fifo_guard("MOE_VERIFIED_LAUNCH_ACK_FIFO");
  test_support::EnvironmentGuard const token_guard("MOE_VERIFIED_LAUNCH_ACK_TOKEN");
  static_cast<void>(::setenv("MOE_VERIFIED_LAUNCH_ACK_FIFO", fifo_path.c_str(), 1));
  static_cast<void>(::setenv("MOE_VERIFIED_LAUNCH_ACK_TOKEN", "r12-test-token-42", 1));

  auto run_payload = [](std::string const& payload) {
    std::istringstream in(payload);
    std::ostringstream out;
    EXPECT_EQ(run_agent_provider_event_forwarder(in, out), 0);
    EXPECT_EQ(out.str(), "{}\n");
  };
  auto assert_no_ack = [&]() {
    std::array<char, 64> buf{};
    EXPECT_EQ(::read(fifo_fd, buf.data(), buf.size()), -1);
  };

  // Missing socket or missing launch_id/provider MUST NOT emit an ack token.
  static_cast<void>(::unsetenv("MOE_AGENT_EVENT_SOCKET"));
  static_cast<void>(::setenv("MOE_AGENT_LAUNCH_ID", "agent-1", 1));
  static_cast<void>(::setenv("MOE_AGENT_PROVIDER", "codex", 1));
  run_payload(R"({"hook_event_name":"SessionStart"})");
  assert_no_ack();

  // Unreachable socket MUST NOT emit an ack token.
  std::filesystem::path const dead_sock = base / "dead.sock";
  static_cast<void>(::setenv("MOE_AGENT_EVENT_SOCKET", dead_sock.c_str(), 1));
  run_payload(R"({"hook_event_name":"SessionStart"})");
  assert_no_ack();

  // Bind live parent event channel socket.
  static_cast<void>(::setenv("MOE_AGENT_EVENT_SOCKET", channel->socket_path().c_str(), 1));

  // Missing launch ID MUST NOT emit an ack token.
  static_cast<void>(::unsetenv("MOE_AGENT_LAUNCH_ID"));
  run_payload(R"({"hook_event_name":"SessionStart"})");
  assert_no_ack();
  static_cast<void>(::setenv("MOE_AGENT_LAUNCH_ID", "agent-1", 1));

  // Malformed JSON, empty object, unknown Codex method, unknown hook name, and terminal
  // SessionEnd MUST NOT emit an ack token.
  run_payload("{}");
  run_payload("not json");
  run_payload(R"({"method":"unknown"})");
  run_payload(R"({"hook_event_name":"BogusHook"})");
  run_payload(R"({"hook_event_name":"SessionEnd"})");
  assert_no_ack();

  // Cross-provider mismatch (Codex app-server method sent under Antigravity provider) MUST NOT
  // emit an ack token.
  static_cast<void>(::setenv("MOE_AGENT_PROVIDER", "antigravity", 1));
  run_payload(R"({"method":"thread/started"})");
  assert_no_ack();

  // Recognized Codex SessionStart AND thread/started with live socket delivery emit exact token.
  static_cast<void>(::setenv("MOE_AGENT_PROVIDER", "codex", 1));
  run_payload(R"({"hook_event_name":"SessionStart"})");
  std::array<char, 64> buf{};
  ssize_t const n = ::read(fifo_fd, buf.data(), buf.size());
  ASSERT_GT(n, 0);
  EXPECT_EQ(std::string(buf.data(), static_cast<std::size_t>(n)), "r12-test-token-42\n");

  run_payload(R"({"method":"thread/started"})");
  ssize_t const n_codex_method = ::read(fifo_fd, buf.data(), buf.size());
  ASSERT_GT(n_codex_method, 0);
  EXPECT_EQ(std::string(buf.data(), static_cast<std::size_t>(n_codex_method)),
            "r12-test-token-42\n");

  // Recognized Antigravity camelCase hookEventName emits exact token after live delivery.
  static_cast<void>(::setenv("MOE_AGENT_PROVIDER", "antigravity", 1));
  run_payload(R"({"hookEventName":"SessionStart","conversationId":"c-1"})");
  ssize_t const n2 = ::read(fifo_fd, buf.data(), buf.size());
  ASSERT_GT(n2, 0);
  EXPECT_EQ(std::string(buf.data(), static_cast<std::size_t>(n2)), "r12-test-token-42\n");

  ::close(fifo_fd);
}

TEST(AgentProviderEventChannelTest,
     ProviderSessionCollisionRejectedForProtectedLaunchPreservesBothSessions) {
  AgentSessionRegistry registry;
  AgentSessionLocation const loc_one{
      .tray_key = "anonymous:1",
      .tray_label = "tray 1",
      .workspace_path = "/tmp/ws",
      .pane_id = pane(1),
  };
  AgentSessionLocation const loc_two{
      .tray_key = "anonymous:1",
      .tray_label = "tray 1",
      .workspace_path = "/tmp/ws",
      .pane_id = pane(2),
  };
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("agent-1"),
          .provider = AgentProvider::CODEX,
          .provider_session_id = ProviderSessionId("conv-existing"),
          .location = loc_one,
      },
      AgentSessionTimestamp(100));
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("agent-2"),
          .provider = AgentProvider::CODEX,
          .provider_session_id = std::nullopt,
          .location = loc_two,
      },
      AgentSessionTimestamp(200));

  std::string const colliding_event =
      R"({"launchId":"agent-2","provider":"codex","trayKey":"anonymous:1","paneId":2,)"
      R"("payload":"{\"hook_event_name\":\"SessionStart\",\"session_id\":\"conv-existing\"}"})";
  auto resolve_loc = [&](std::string_view const tray_key,
                         PaneId const pane_id) -> std::optional<AgentSessionLocation> {
    if (tray_key == "anonymous:1" && pane_id == pane(2)) {
      return loc_two;
    }
    return std::nullopt;
  };

  // R13-H3: Protected discussion handoff launch MUST fail closed on provider-session collision
  // without discarding agent-2 or relocating/mutating existing agent-1.
  AgentProviderEventRouteResult const rejected = route_forwarded_provider_event(
      registry, colliding_event,
      AgentProviderEventRouteContext{
          .received_at = AgentSessionTimestamp(300),
          .is_pane_visible = {},
          .resolve_pane_location = resolve_loc,
          .allocate_session_id = {},
          .reject_provider_session_collision =
              [](AgentSessionId const& id) { return id == AgentSessionId("agent-2"); },
      });
  EXPECT_TRUE(rejected.provider_session_collision);
  EXPECT_EQ(rejected.colliding_launch_id, AgentSessionId("agent-2"));
  EXPECT_EQ(rejected.existing_session_id, AgentSessionId("agent-1"));
  EXPECT_FALSE(rejected.session_id.has_value());
  EXPECT_FALSE(rejected.state_changed);
  ASSERT_NE(registry.find(AgentSessionId("agent-2")), nullptr);
  EXPECT_FALSE(registry.find(AgentSessionId("agent-2"))->provider_session_id.has_value());
  ASSERT_NE(registry.find(AgentSessionId("agent-1")), nullptr);
  EXPECT_EQ(registry.find(AgentSessionId("agent-1"))->location.pane_id, pane(1));

  // R14-H3: After rolling back / discarding the colliding launch, a late or shutdown-time hook
  // carrying that revoked launchId MUST be dropped before native-ID fallback or manual adoption
  // can relocate or mutate agent-1.
  ASSERT_TRUE(registry.discard_unidentified_launch(AgentSessionId("agent-2")));
  AgentProviderEventRouteResult const revoked = route_forwarded_provider_event(
      registry, colliding_event,
      AgentProviderEventRouteContext{
          .received_at = AgentSessionTimestamp(350),
          .is_pane_visible = {},
          .resolve_pane_location = resolve_loc,
          .allocate_session_id = {},
          .reject_provider_session_collision = {},
          .is_revoked_launch =
              [](AgentSessionId const& id) { return id == AgentSessionId("agent-2"); },
      });
  EXPECT_FALSE(revoked.provider_session_collision);
  EXPECT_FALSE(revoked.session_id.has_value());
  EXPECT_FALSE(revoked.state_changed);
  EXPECT_FALSE(revoked.activity_updated);
  ASSERT_TRUE(revoked.error.has_value());
  EXPECT_NE(revoked.error.value_or("").find("revoked"), std::string::npos);
  EXPECT_EQ(registry.find(AgentSessionId("agent-2")), nullptr);
  ASSERT_NE(registry.find(AgentSessionId("agent-1")), nullptr);
  EXPECT_EQ(registry.find(AgentSessionId("agent-1"))->location.pane_id, pane(1));
  EXPECT_EQ(registry.ordered_active_sessions().size(), 1U);

  // Non-protected (ordinary CLI/resume) launch retains Slice 1 deduplication & relocation.
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId("agent-3"),
          .provider = AgentProvider::CODEX,
          .provider_session_id = std::nullopt,
          .location = loc_two,
      },
      AgentSessionTimestamp(375));
  std::string const ordinary_colliding_event =
      R"({"launchId":"agent-3","provider":"codex","trayKey":"anonymous:1","paneId":2,)"
      R"("payload":"{\"hook_event_name\":\"SessionStart\",\"session_id\":\"conv-existing\"}"})";
  AgentProviderEventRouteResult const adopted =
      route_forwarded_provider_event(registry, ordinary_colliding_event,
                                     AgentProviderEventRouteContext{
                                         .received_at = AgentSessionTimestamp(400),
                                         .is_pane_visible = {},
                                         .resolve_pane_location = resolve_loc,
                                         .allocate_session_id = {},
                                         .reject_provider_session_collision = {},
                                     });
  EXPECT_FALSE(adopted.provider_session_collision);
  EXPECT_EQ(adopted.session_id, AgentSessionId("agent-1"));
  EXPECT_EQ(registry.find(AgentSessionId("agent-3")), nullptr);
  ASSERT_NE(registry.find(AgentSessionId("agent-1")), nullptr);
  EXPECT_EQ(registry.find(AgentSessionId("agent-1"))->location.pane_id, pane(2));
}

}  // namespace
}  // namespace moe::parent
