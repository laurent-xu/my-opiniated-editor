#include "src/parent/agent/agent_session_runtime.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session_picker_model.h"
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

AgentSessionId require_session_id(std::optional<AgentSessionId> const& id) {
  if (!id.has_value()) {
    throw std::logic_error("expected agent session id");
  }
  return *id;
}

AgentSessionLocation location(std::string const& tray_key, PaneId::Value const pane_id,
                              std::filesystem::path workspace) {
  return AgentSessionLocation{
      .tray_key = tray_key,
      .tray_label = tray_key,
      .workspace_path = std::move(workspace),
      .pane_id = pane(pane_id),
  };
}

TEST(AgentSessionRuntimeTest, RefusesBusyPaneAndPersistsRestartReconciliation) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-test";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentProviderCommands const commands{
      .codex = {"/bin/fake-codex"},
      .claude_code = {"/bin/fake-claude"},
      .antigravity = {"/bin/fake-agy"},
  };

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, commands, AgentSessionTimestamp(1000));

  // Busy pane is refused safely.
  AgentLaunchPlan const refused =
      runtime.prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/false, *channel, AgentSessionTimestamp(1100));
  EXPECT_FALSE(refused.session_id.has_value());
  EXPECT_TRUE(refused.error.has_value());

  // Prompt-ready pane succeeds and starts in SEEN_IDLE until a turn begins.
  AgentLaunchPlan const launched =
      runtime.prepare_launch(AgentProvider::ANTIGRAVITY, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1200));
  AgentSessionId const launched_id = require_session_id(launched.session_id);
  EXPECT_FALSE(launched.command.empty());
  ASSERT_NE(runtime.find(launched_id), nullptr);
  EXPECT_EQ(runtime.find(launched_id)->state, AgentSessionState::SEEN_IDLE);

  // Starting a turn transitions the session into WORKING and records the prompt snippet.
  std::string const turn_start =
      R"({"launchId":")" + launched_id.value() +
      R"(","provider":"antigravity","payload":"{\"hookEventName\":\"PreInvocation\",\"lastUserInput\":\"  Fix\\n  auth flow  \"}"})";
  AgentProviderEventRouteResult const started_turn = runtime.handle_provider_event(
      turn_start, AgentProviderEventRouteContext{
                      .received_at = AgentSessionTimestamp(1250),
                      .is_pane_visible = [](std::string_view, PaneId) { return false; },
                      .resolve_pane_location = {},
                      .allocate_session_id = {},
                  });
  EXPECT_TRUE(started_turn.state_changed);
  EXPECT_EQ(runtime.find(launched_id)->state, AgentSessionState::WORKING);
  EXPECT_EQ(runtime.find(launched_id)->prompt_snippet, std::optional<std::string>("Fix auth flow"));
  std::vector<AgentSessionPickerRow> const picker_rows =
      build_agent_picker_rows(runtime, AgentPickerView::RECENT, AgentSessionTimestamp(1260));
  ASSERT_EQ(picker_rows.size(), 1U);
  EXPECT_NE(picker_rows[0].display_line.find("Fix auth flow"), std::string::npos);

  // Working archive requires confirmation bound to matching session ID and generation.
  EXPECT_EQ(runtime.request_archive(launched_id, AgentSessionTimestamp(1300)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  EXPECT_EQ(runtime.pending_archive_confirmation(), launched_id);
  ASSERT_TRUE(runtime.pending_archive_confirmation_generation().has_value());
  AgentArchiveResolution const canceled = runtime.resolve_archive_confirmation(
      AgentArchiveConfirmationInput{
          .confirmed = false,
          .expected_id = launched_id,
          .expected_generation = runtime.pending_archive_confirmation_generation(),
      },
      AgentSessionTimestamp(1350));
  EXPECT_FALSE(canceled.archived);
  EXPECT_FALSE(canceled.rejected);

  // Simulated restart reconciles WORKING -> NEEDS_ACTION(INTERRUPTED).
  AgentSessionRuntime reloaded =
      AgentSessionRuntime::load(store_path, commands, AgentSessionTimestamp(5000));
  AgentSession const* const after_restart = reloaded.find(launched_id);
  ASSERT_NE(after_restart, nullptr);
  EXPECT_EQ(after_restart->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(after_restart->needs_action_reason, AgentNeedsActionReason::INTERRUPTED);

  // Resume without provider session ID records PROVIDER_HISTORY_UNAVAILABLE.
  AgentResumePlan const missing_history =
      reloaded.prepare_resume(launched_id, location("anonymous:1", 1, temp_dir), *channel);
  EXPECT_TRUE(missing_history.error.has_value());
  EXPECT_EQ(reloaded.find(launched_id)->resume_failure_reason,
            AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE);
}

TEST(AgentSessionRuntimeTest, HandlesVisibilityArchiveAndResumeEndToEnd) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-e2e";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentLaunchPlan const launch =
      runtime.prepare_launch(AgentProvider::CLAUDE_CODE, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1100));
  AgentSessionId const session_id = require_session_id(launch.session_id);

  // Deliver Stop event while pane is hidden -> UNREAD_FINISHED.
  std::string const forwarded =
      R"({"launchId":")" + session_id.value() +
      R"(","provider":"claude","payload":"{\"session_id\":\"cl-9\",\"hook_event_name\":\"Stop\"}"})";
  AgentProviderEventRouteResult const routed = runtime.handle_provider_event(
      forwarded, AgentProviderEventRouteContext{
                     .received_at = AgentSessionTimestamp(1200),
                     .is_pane_visible = [](std::string_view, PaneId) { return false; },
                     .resolve_pane_location = {},
                     .allocate_session_id = {},
                 });
  EXPECT_TRUE(routed.state_changed);
  ASSERT_NE(runtime.find(session_id), nullptr);
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(runtime.find(session_id)->provider_session_id, ProviderSessionId("cl-9"));

  // Focusing onto the pane acknowledges B -> D (and is idempotent on repeat).
  EXPECT_TRUE(
      runtime.acknowledge_focused_pane("anonymous:1", pane(1), AgentSessionTimestamp(1300)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::SEEN_IDLE);
  EXPECT_FALSE(
      runtime.acknowledge_focused_pane("anonymous:1", pane(1), AgentSessionTimestamp(1310)));

  // Idle session archives immediately without confirmation, then resumes into D only on commit.
  EXPECT_EQ(runtime.request_archive(session_id, AgentSessionTimestamp(1400)),
            AgentArchiveOutcome::ARCHIVED);
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::ARCHIVED);

  AgentSessionLocation const resume_target = location("anonymous:1", 2, temp_dir);
  AgentResumePlan const resumed = runtime.prepare_resume(session_id, resume_target, *channel);
  EXPECT_FALSE(resumed.error.has_value());
  EXPECT_FALSE(resumed.command.empty());
  // Before commit_resume, failed launch preserves ARCHIVED state cleanly.
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::ARCHIVED);

  EXPECT_TRUE(runtime.commit_resume(session_id, resume_target, AgentSessionTimestamp(1500)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(runtime.find(session_id)->location.pane_id, pane(2));
}

TEST(AgentSessionRuntimeTest, ReconcilesExitedAndMissingPanesAndRecoversCorruptStore) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-reconcile";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));

  // Unidentified launch that returns immediately to shell prompt is discarded with a notice.
  AgentLaunchPlan const failed_start =
      runtime.prepare_launch(AgentProvider::CLAUDE_CODE, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1100));
  AgentSessionId const failed_id = require_session_id(failed_start.session_id);
  EXPECT_TRUE(runtime.reconcile_pane_returned_to_prompt("anonymous:1", pane(1),
                                                        AgentSessionTimestamp(1150)));
  EXPECT_EQ(runtime.find(failed_id), nullptr);
  ASSERT_TRUE(runtime.status_notice().has_value());

  // Identified working launch whose process crashes back to shell prompt becomes INTERRUPTED.
  AgentLaunchPlan const crashed =
      runtime.prepare_launch(AgentProvider::CODEX, location("anonymous:1", 2, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1200));
  AgentSessionId const crashed_id = require_session_id(crashed.session_id);
  std::string const started =
      R"({"launchId":")" + crashed_id.value() +
      R"(","provider":"codex","payload":"{\"session_id\":\"cx-1\",\"hook_event_name\":\"UserPromptSubmit\"}"})";
  static_cast<void>(runtime.handle_provider_event(
      started, AgentProviderEventRouteContext{
                   .received_at = AgentSessionTimestamp(1210),
                   .is_pane_visible = [](std::string_view, PaneId) { return false; },
                   .resolve_pane_location = {},
                   .allocate_session_id = {},
               }));
  EXPECT_TRUE(runtime.reconcile_pane_returned_to_prompt("anonymous:1", pane(2),
                                                        AgentSessionTimestamp(1250)));
  ASSERT_NE(runtime.find(crashed_id), nullptr);
  EXPECT_EQ(runtime.find(crashed_id)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(runtime.find(crashed_id)->needs_action_reason, AgentNeedsActionReason::INTERRUPTED);

  // Corrupted store recovers cleanly on startup instead of throwing.
  std::filesystem::path const corrupt_path = temp_dir / "corrupt_sessions.pb";
  {
    std::ofstream out(corrupt_path, std::ios::binary);
    out << "not-a-valid-protobuf";
  }
  AgentSessionRuntime const recovered = AgentSessionRuntime::load_or_recover(
      corrupt_path, AgentProviderCommands{}, AgentSessionTimestamp(2000));
  EXPECT_TRUE(recovered.ordered_active_sessions().empty());
  EXPECT_TRUE(recovered.status_notice().has_value());
  EXPECT_TRUE(std::filesystem::exists(corrupt_path.string() + ".corrupt"));
}

TEST(AgentSessionRuntimeTest, AppliesOscProgramStatusForApprovalsQuestionsAndIdleRecovery) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-osc7501";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentLaunchPlan const launch =
      runtime.prepare_launch(AgentProvider::ANTIGRAVITY, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1100));
  AgentSessionId const session_id = require_session_id(launch.session_id);

  // Unrelated app (e.g. terraform) on the pane is ignored.
  EXPECT_FALSE(runtime.handle_program_status("anonymous:1", pane(1),
                                             OscProgramStatusEvent{
                                                 .state = OscProgramState::BLOCKED,
                                                 .blocked_kind = OscBlockedKind::PERMISSION,
                                                 .app = "terraform",
                                             },
                                             /*pane_visible=*/false, AgentSessionTimestamp(1110)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::SEEN_IDLE);

  // Startup auth/folder-trust prompt transitions to NEEDS_ACTION and clears back to SEEN_IDLE on
  // state=idle.
  EXPECT_TRUE(runtime.handle_program_status("anonymous:1", pane(1),
                                            OscProgramStatusEvent{
                                                .state = OscProgramState::BLOCKED,
                                                .blocked_kind = OscBlockedKind::AUTH,
                                                .app = "antigravity",
                                            },
                                            /*pane_visible=*/false, AgentSessionTimestamp(1120)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(runtime.find(session_id)->needs_action_reason, AgentNeedsActionReason::AUTHENTICATION);

  EXPECT_TRUE(runtime.handle_program_status("anonymous:1", pane(1),
                                            OscProgramStatusEvent{
                                                .state = OscProgramState::IDLE,
                                                .blocked_kind = std::nullopt,
                                                .app = "antigravity",
                                            },
                                            /*pane_visible=*/false, AgentSessionTimestamp(1130)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::SEEN_IDLE);

  // Working -> blocked(permission) -> working -> blocked(question) -> working -> done(hidden).
  EXPECT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "antigravity"},
      /*pane_visible=*/false, AgentSessionTimestamp(1140)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::WORKING);

  EXPECT_TRUE(runtime.handle_program_status("anonymous:1", pane(1),
                                            OscProgramStatusEvent{
                                                .state = OscProgramState::BLOCKED,
                                                .blocked_kind = OscBlockedKind::PERMISSION,
                                                .app = "antigravity",
                                            },
                                            /*pane_visible=*/false, AgentSessionTimestamp(1150)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(runtime.find(session_id)->needs_action_reason, AgentNeedsActionReason::PERMISSION);

  EXPECT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "antigravity"},
      /*pane_visible=*/false, AgentSessionTimestamp(1160)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::WORKING);

  EXPECT_TRUE(runtime.handle_program_status("anonymous:1", pane(1),
                                            OscProgramStatusEvent{
                                                .state = OscProgramState::BLOCKED,
                                                .blocked_kind = OscBlockedKind::QUESTION,
                                                .app = "antigravity",
                                            },
                                            /*pane_visible=*/false, AgentSessionTimestamp(1170)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(runtime.find(session_id)->needs_action_reason,
            AgentNeedsActionReason::STRUCTURED_INPUT);

  EXPECT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::DONE, .app = "antigravity"},
      /*pane_visible=*/false, AgentSessionTimestamp(1180)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::UNREAD_FINISHED);

  // Subsequent idle/done signals while pane stays hidden must NOT clear UNREAD_FINISHED.
  EXPECT_FALSE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::IDLE, .app = "antigravity"},
      /*pane_visible=*/false, AgentSessionTimestamp(1190)));
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::UNREAD_FINISHED);
}

TEST(AgentSessionRuntimeTest, OpensSidePaneByDefaultAndTogglesVisibility) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-side-pane";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  EXPECT_TRUE(runtime.side_pane_open());
  EXPECT_FALSE(runtime.toggle_side_pane());
  EXPECT_FALSE(runtime.side_pane_open());
  EXPECT_TRUE(runtime.toggle_side_pane());
  EXPECT_TRUE(runtime.side_pane_open());

  runtime.set_side_pane_open(false);
  EXPECT_FALSE(runtime.side_pane_open());

  AgentSessionRuntime const recovered = AgentSessionRuntime::load_or_recover(
      store_path, AgentProviderCommands{}, AgentSessionTimestamp(1100));
  EXPECT_TRUE(recovered.side_pane_open());
}

TEST(AgentSessionRuntimeTest, ConfiguredAntigravityCommandDefaultsToAgy) {
  test_support::EnvironmentGuard const agy_guard("MOE_AGY_COMMAND");
  static_cast<void>(::unsetenv("MOE_AGY_COMMAND"));

  AgentProviderCommands const defaults = configured_agent_provider_commands();
  EXPECT_EQ(defaults.antigravity, (std::vector<std::string>{"agy"}));

  static_cast<void>(::setenv("MOE_AGY_COMMAND", "/custom/agy --mode auto", 1));
  AgentProviderCommands const overridden = configured_agent_provider_commands();
  EXPECT_EQ(overridden.antigravity, (std::vector<std::string>{"/custom/agy", "--mode", "auto"}));
}

TEST(AgentSessionRuntimeTest, MarksExitedIdleSessionsClosedPersistsAndResumes) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-closed";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentProviderCommands const commands{
      .codex = {"/bin/fake-codex"},
      .claude_code = {"/bin/fake-claude"},
      .antigravity = {"/bin/fake-agy"},
  };

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, commands, AgentSessionTimestamp(1000));

  // Launch and identify two Claude sessions: one returns to prompt, one loses its foreground proc.
  AgentLaunchPlan const first =
      runtime.prepare_launch(AgentProvider::CLAUDE_CODE, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1100));
  AgentSessionId const first_id = require_session_id(first.session_id);
  std::string const stop_first =
      R"({"launchId":")" + first_id.value() +
      R"(","provider":"claude","payload":"{\"session_id\":\"cl-closed-1\",\"hook_event_name\":\"Stop\"}"})";
  static_cast<void>(runtime.handle_provider_event(
      stop_first, AgentProviderEventRouteContext{
                      .received_at = AgentSessionTimestamp(1200),
                      .is_pane_visible = [](std::string_view, PaneId) { return true; },
                      .resolve_pane_location = {},
                      .allocate_session_id = {},
                  }));
  EXPECT_EQ(runtime.find(first_id)->state, AgentSessionState::SEEN_IDLE);

  // Returning to prompt marks the idle session CLOSED and frees the pane.
  EXPECT_TRUE(runtime.reconcile_pane_returned_to_prompt("anonymous:1", pane(1),
                                                        AgentSessionTimestamp(1300)));
  EXPECT_EQ(runtime.find(first_id)->state, AgentSessionState::CLOSED);
  EXPECT_EQ(runtime.find_active_for_pane("anonymous:1", pane(1)), nullptr);
  EXPECT_EQ(runtime.attention_counts().agents, 0U);

  // Second session detected via foreground-process polling only after grace period.
  AgentLaunchPlan const second =
      runtime.prepare_launch(AgentProvider::CODEX, location("anonymous:1", 2, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1400));
  AgentSessionId const second_id = require_session_id(second.session_id);
  std::string const stop_second =
      R"({"launchId":")" + second_id.value() +
      R"(","provider":"codex","payload":"{\"session_id\":\"cx-closed-2\",\"hook_event_name\":\"Stop\"}"})";
  static_cast<void>(runtime.handle_provider_event(
      stop_second, AgentProviderEventRouteContext{
                       .received_at = AgentSessionTimestamp(1500),
                       .is_pane_visible = [](std::string_view, PaneId) { return false; },
                       .resolve_pane_location = {},
                       .allocate_session_id = {},
                   }));
  EXPECT_EQ(runtime.find(second_id)->state, AgentSessionState::UNREAD_FINISHED);

  // Within grace window, missing foreground process does NOT close yet.
  EXPECT_EQ(runtime.reconcile_exited_pane_processes([](std::string_view, PaneId) { return false; },
                                                    AgentSessionTimestamp(2000), 2000),
            0U);
  EXPECT_EQ(runtime.find(second_id)->state, AgentSessionState::UNREAD_FINISHED);

  // After grace window, missing foreground process marks it CLOSED.
  EXPECT_EQ(runtime.reconcile_exited_pane_processes([](std::string_view, PaneId) { return false; },
                                                    AgentSessionTimestamp(4000), 2000),
            1U);
  EXPECT_EQ(runtime.find(second_id)->state, AgentSessionState::CLOSED);

  // Persisted CLOSED state survives reload and can be resumed.
  AgentSessionRuntime reloaded =
      AgentSessionRuntime::load(store_path, commands, AgentSessionTimestamp(5000));
  ASSERT_NE(reloaded.find(first_id), nullptr);
  EXPECT_EQ(reloaded.find(first_id)->state, AgentSessionState::CLOSED);
  ASSERT_NE(reloaded.find(second_id), nullptr);
  EXPECT_EQ(reloaded.find(second_id)->state, AgentSessionState::CLOSED);

  AgentSessionLocation const target = location("anonymous:1", 1, temp_dir);
  AgentResumePlan const resume_plan = reloaded.prepare_resume(first_id, target, *channel);
  EXPECT_FALSE(resume_plan.error.has_value());
  EXPECT_FALSE(resume_plan.command.empty());
  EXPECT_TRUE(reloaded.commit_resume(first_id, target, AgentSessionTimestamp(5100)));
  EXPECT_EQ(reloaded.find(first_id)->state, AgentSessionState::SEEN_IDLE);
}

TEST(AgentSessionRuntimeTest, ForwardsWorkspacePathForRepoWidePermissionInstrumentation) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-repo-perms";
  std::filesystem::remove_all(temp_dir);

  std::filesystem::path const repo = temp_dir / "demo-repo";
  std::filesystem::path const wt = repo / "feat-a";
  std::filesystem::path const agy_projects_dir = temp_dir / "agy-projects";
  std::filesystem::create_directories(repo / ".bare" / "worktrees" / "feat-a");
  std::filesystem::create_directories(wt);
  {
    std::ofstream out(repo / ".git");
    out << "gitdir: ./.bare\n";
  }
  {
    std::ofstream out(repo / ".bare" / "worktrees" / "feat-a" / "commondir");
    out << "../..\n";
  }
  {
    std::ofstream out(wt / ".git");
    out << "gitdir: ../.bare/worktrees/feat-a\n";
  }

  test_support::EnvironmentGuard const agy_projects_guard("MOE_AGY_PROJECTS_DIR");
  static_cast<void>(::setenv("MOE_AGY_PROJECTS_DIR", agy_projects_dir.c_str(), 1));

  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");
  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));

  AgentSessionLocation const wt_loc = location("worktree:" + wt.string(), 1, wt);
  AgentLaunchPlan const agy_launch =
      runtime.prepare_launch(AgentProvider::ANTIGRAVITY, wt_loc, /*pane_prompt_ready=*/true,
                             *channel, AgentSessionTimestamp(1100));
  AgentSessionId const agy_session_id = require_session_id(agy_launch.session_id);
  EXPECT_NE(std::ranges::find(agy_launch.command, "--project"), agy_launch.command.end());

  // Bind conversation ID, close, and verify resume omits --project (agy uses conversation's
  // project).
  std::string const bind_event =
      R"({"launchId":")" + agy_session_id.value() +
      R"(","provider":"antigravity","payload":"{\"conversationId\":\"conv-wt-1\",\"hookEventName\":\"Stop\",\"fullyIdle\":true}"})";
  static_cast<void>(runtime.handle_provider_event(
      bind_event, AgentProviderEventRouteContext{
                      .received_at = AgentSessionTimestamp(1200),
                      .is_pane_visible = [](std::string_view, PaneId) { return true; },
                      .resolve_pane_location = {},
                      .allocate_session_id = {},
                  }));
  AgentResumePlan const agy_resume = runtime.prepare_resume(agy_session_id, wt_loc, *channel);
  ASSERT_FALSE(agy_resume.error.has_value());
  EXPECT_EQ(std::ranges::find(agy_resume.command, "--project"), agy_resume.command.end());
  EXPECT_NE(std::ranges::find(agy_resume.command, "--resume"), agy_resume.command.end());

  // Codex launch and resume both receive project_root_markers=[".bare"].
  AgentSessionLocation const wt_loc_2 = location("worktree:" + wt.string(), 2, wt);
  AgentLaunchPlan const codex_launch =
      runtime.prepare_launch(AgentProvider::CODEX, wt_loc_2, /*pane_prompt_ready=*/true, *channel,
                             AgentSessionTimestamp(1300));
  ASSERT_TRUE(codex_launch.session_id.has_value());
  EXPECT_NE(std::ranges::find(codex_launch.command, R"(project_root_markers=[".bare"])"),
            codex_launch.command.end());
}

TEST(AgentSessionRuntimeTest, ArchiveConfirmationEnforcesTargetGenerationAndLifecycleExpiry) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-archive-gen";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentSessionId const s1 = require_session_id(
      runtime
          .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                          *channel, AgentSessionTimestamp(1100))
          .session_id);
  AgentSessionId const s2 = require_session_id(
      runtime
          .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 2, temp_dir), true,
                          *channel, AgentSessionTimestamp(1110))
          .session_id);
  ASSERT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(1120)));
  ASSERT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(2),
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(1130)));

  EXPECT_EQ(runtime.request_archive(s1, AgentSessionTimestamp(1200)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  ASSERT_EQ(runtime.pending_archive_confirmation(), s1);
  ASSERT_TRUE(runtime.pending_archive_confirmation_generation().has_value());
  std::uint64_t const gen1 = runtime.pending_archive_confirmation_generation().value_or(0U);
  EXPECT_GE(gen1, 1U);

  // Competing live working agent MUST NOT overwrite s1's pending confirmation!
  EXPECT_EQ(runtime.request_archive(s2, AgentSessionTimestamp(1210)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  EXPECT_EQ(runtime.pending_archive_confirmation(), s1);
  EXPECT_EQ(runtime.pending_archive_confirmation_generation().value_or(0U), gen1);

  // Missing ID or missing/zero generation MUST be rejected without clearing pending confirmation!
  AgentArchiveResolution const missing_fields = runtime.resolve_archive_confirmation(
      AgentArchiveConfirmationInput{.confirmed = true}, AgentSessionTimestamp(1215));
  EXPECT_TRUE(missing_fields.rejected);
  EXPECT_FALSE(missing_fields.archived);
  EXPECT_EQ(runtime.pending_archive_confirmation(), s1);

  AgentArchiveResolution const zero_gen = runtime.resolve_archive_confirmation(
      AgentArchiveConfirmationInput{
          .confirmed = true, .expected_id = s1, .expected_generation = 0U},
      AgentSessionTimestamp(1216));
  EXPECT_TRUE(zero_gen.rejected);
  EXPECT_FALSE(zero_gen.archived);
  EXPECT_EQ(runtime.pending_archive_confirmation(), s1);

  // Wrong ID or stale generation MUST be rejected without clearing pending confirmation!
  AgentArchiveResolution const bad_id = runtime.resolve_archive_confirmation(
      AgentArchiveConfirmationInput{
          .confirmed = true, .expected_id = s2, .expected_generation = gen1},
      AgentSessionTimestamp(1220));
  EXPECT_TRUE(bad_id.rejected);
  EXPECT_FALSE(bad_id.archived);
  EXPECT_EQ(runtime.pending_archive_confirmation(), s1);

  AgentArchiveResolution const bad_gen = runtime.resolve_archive_confirmation(
      AgentArchiveConfirmationInput{
          .confirmed = true, .expected_id = s1, .expected_generation = gen1 + 5U},
      AgentSessionTimestamp(1230));
  EXPECT_TRUE(bad_gen.rejected);
  EXPECT_FALSE(bad_gen.archived);
  EXPECT_EQ(runtime.pending_archive_confirmation(), s1);

  // Leaving WORKING automatically expires pending archive confirmation!
  ASSERT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1), OscProgramStatusEvent{.state = OscProgramState::IDLE, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(1240)));
  EXPECT_FALSE(runtime.pending_archive_confirmation().has_value());
  EXPECT_FALSE(runtime.pending_archive_confirmation_generation().has_value());

  // Periodic stale-working maintenance MUST also expire pending archive confirmation immediately,
  // even if the session subsequently returns to WORKING!
  ASSERT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(2000)));
  EXPECT_EQ(runtime.request_archive(s1, AgentSessionTimestamp(2010)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  ASSERT_EQ(runtime.pending_archive_confirmation(), s1);
  ASSERT_TRUE(runtime.pending_archive_confirmation_generation().has_value());
  std::uint64_t const gen2 = runtime.pending_archive_confirmation_generation().value_or(0U);
  EXPECT_GT(gen2, gen1);

  AgentSessionTimestamp const stale_time(2000 + AGENT_STALE_WORKING_MS + 1000);
  EXPECT_GE(runtime.run_periodic_maintenance(stale_time), 1U);
  EXPECT_FALSE(runtime.pending_archive_confirmation().has_value());
  EXPECT_FALSE(runtime.pending_archive_confirmation_generation().has_value());

  // Returning to WORKING after stale maintenance MUST NOT revive the expired confirmation!
  ASSERT_TRUE(runtime.handle_program_status(
      "anonymous:1", pane(1),
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(stale_time.milliseconds_since_epoch() + 100)));
  EXPECT_FALSE(runtime.pending_archive_confirmation().has_value());
  AgentArchiveResolution const stale_confirm = runtime.resolve_archive_confirmation(
      AgentArchiveConfirmationInput{
          .confirmed = true, .expected_id = s1, .expected_generation = gen2},
      AgentSessionTimestamp(stale_time.milliseconds_since_epoch() + 200));
  EXPECT_FALSE(stale_confirm.archived);
}

TEST(AgentSessionRuntimeTest, SessionIdsAreMonotonicAcrossUnidentifiedExitAndRestart) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-monotonic-ids";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  // Launch agent-1 without recording a provider session ID, then restart (which reconciles and
  // discards unidentified launches so zero sessions remain on disk!).
  {
    AgentSessionRuntime runtime =
        AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
    AgentSessionId const s1 = require_session_id(
        runtime
            .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                            *channel, AgentSessionTimestamp(1100))
            .session_id);
    ASSERT_EQ(s1, AgentSessionId("agent-1"));
  }

  // Reloading after restart discards unidentified agent-1, yet the next allocated ID MUST be
  // agent-2 (never reusing historical agent-1)!
  {
    AgentSessionRuntime restarted =
        AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(2000));
    EXPECT_TRUE(restarted.ordered_active_sessions().empty());
    AgentSessionId const s2 = require_session_id(
        restarted
            .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                            *channel, AgentSessionTimestamp(2100))
            .session_id);
    EXPECT_EQ(s2, AgentSessionId("agent-2"));

    // Exiting unidentified agent-2 also preserves monotonic sequence across a second restart!
    ASSERT_TRUE(restarted.reconcile_pane_returned_to_prompt("anonymous:1", pane(1),
                                                            AgentSessionTimestamp(2200)));
  }

  {
    AgentSessionRuntime restarted_again =
        AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(3000));
    EXPECT_TRUE(restarted_again.ordered_active_sessions().empty());
    AgentSessionId const s3 = require_session_id(
        restarted_again
            .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                            *channel, AgentSessionTimestamp(3100))
            .session_id);
    EXPECT_EQ(s3, AgentSessionId("agent-3"));
  }
}

TEST(AgentSessionRuntimeTest, CorruptRegistryRecoveryHonorsHistoricalSessionIdFloor) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-recovery-floor";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  {
    std::ofstream corrupt(store_path, std::ios::binary | std::ios::trunc);
    corrupt << "corrupt-protobuf-payload";
  }
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  // R5-M3: Recovering from an unreadable registry starts empty, then applying historical
  // discussion implementer bindings raises the allocation floor so agent-1..agent-41 are never
  // aliased even after recovery and subsequent restarts!
  {
    AgentSessionRuntime recovered = AgentSessionRuntime::load_or_recover(
        store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
    recovered.record_historical_session_id_floor(AgentSessionId("agent-41"));
    AgentSessionId const next_id = require_session_id(
        recovered
            .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                            *channel, AgentSessionTimestamp(1100))
            .session_id);
    EXPECT_EQ(next_id, AgentSessionId("agent-42"));
  }
  {
    AgentSessionRuntime reloaded =
        AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(2000));
    AgentSessionId const next_id = require_session_id(
        reloaded
            .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                            *channel, AgentSessionTimestamp(2100))
            .session_id);
    EXPECT_EQ(next_id, AgentSessionId("agent-43"));
  }
}

TEST(AgentSessionRuntimeTest, RollbackLaunchCanForceDiscardAlreadyIdentifiedProvisionalSession) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-rollback-identified";
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentSessionId const id = require_session_id(
      runtime
          .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                          *channel, AgentSessionTimestamp(1100))
          .session_id);

  // Provider hook identifies the provisional launch before watcher confirmation times out.
  std::string const forwarded =
      R"({"launchId":")" + id.value() +
      R"(","provider":"codex","payload":"{\"session_id\":\"codex-prov-77\",\"hook_event_name\":\"Stop\"}"})";
  AgentProviderEventRouteResult const routed = runtime.handle_provider_event(
      forwarded,
      AgentProviderEventRouteContext{
          .received_at = AgentSessionTimestamp(1150),
          .is_pane_visible = [](std::string_view, PaneId) { return false; },
          .resolve_pane_location = [&](std::string_view,
                                       PaneId) { return location("anonymous:1", 1, temp_dir); },
          .allocate_session_id = {},
      });
  EXPECT_TRUE(routed.state_changed);
  ASSERT_NE(runtime.find(id), nullptr);
  EXPECT_TRUE(runtime.find(id)->provider_session_id.has_value());

  // Default rollback_launch preserves identified sessions, whereas allow_identified=true removes
  // unconfirmed/aborted provisional registrations so no phantom session survives.
  runtime.rollback_launch(id);
  EXPECT_NE(runtime.find(id), nullptr);

  runtime.rollback_launch(id, /*allow_identified=*/true);
  EXPECT_EQ(runtime.find(id), nullptr);

  AgentSessionRuntime reloaded =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(2000));
  EXPECT_EQ(reloaded.find(id), nullptr);
}

TEST(AgentSessionRuntimeTest, MarkResumeFailureSurvivesUnwritableStoreDirectory) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-unwritable-resume";
  std::error_code cleanup_ec;
  std::filesystem::permissions(temp_dir, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, cleanup_ec);
  std::filesystem::remove_all(temp_dir, cleanup_ec);
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentSessionId const id = require_session_id(
      runtime
          .prepare_launch(AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), true,
                          *channel, AgentSessionTimestamp(1100))
          .session_id);
  EXPECT_EQ(runtime.archive_tray("anonymous:1", AgentSessionTimestamp(1200)), 1U);

  // Make the store directory read-only so persist() throws on atomic temp-file creation.
  std::filesystem::permissions(
      temp_dir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
      std::filesystem::perm_options::replace);
  struct RestorePermsGuard {
    std::filesystem::path dir;
    ~RestorePermsGuard() {
      std::error_code ignored;
      std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                   std::filesystem::perm_options::replace, ignored);
    }
  } const restore_guard{temp_dir};

  // R10-H4: mark_resume_failure() MUST NOT throw when its own persist() fails!
  EXPECT_NO_THROW(runtime.mark_resume_failure(id, AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED,
                                              "Resume failed: destination pane is busy"));
  ASSERT_NE(runtime.find(id), nullptr);
  EXPECT_EQ(runtime.find(id)->resume_failure_reason,
            AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED);
  ASSERT_TRUE(runtime.status_notice().has_value());
  EXPECT_NE(runtime.status_notice().value_or("").find("destination pane is busy"),
            std::string::npos);
}

TEST(AgentSessionRuntimeTest, RegisterCliLaunchSurvivesUnwritableStoreDirectory) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-unwritable-cli";
  std::error_code cleanup_ec;
  std::filesystem::permissions(temp_dir, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, cleanup_ec);
  std::filesystem::remove_all(temp_dir, cleanup_ec);
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";

  AgentSessionRuntime runtime =
      AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentSessionId const first = runtime.register_cli_launch(
      AgentProvider::CODEX, location("anonymous:1", 1, temp_dir), AgentSessionTimestamp(1100));
  EXPECT_EQ(first.value(), "agent-1");

  std::filesystem::permissions(
      temp_dir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
      std::filesystem::perm_options::replace);
  struct RestorePermsGuard {
    std::filesystem::path dir;
    ~RestorePermsGuard() {
      std::error_code ignored;
      std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                   std::filesystem::perm_options::replace, ignored);
    }
  } const restore_guard{temp_dir};

  // R11-H2: Manual CLI registration via workspace IPC MUST NOT throw when store_dir is read-only.
  AgentSessionId second("unset");
  EXPECT_NO_THROW(second = runtime.register_cli_launch(AgentProvider::CODEX,
                                                       location("anonymous:1", 2, temp_dir),
                                                       AgentSessionTimestamp(1200)));
  EXPECT_EQ(second.value(), "agent-2");
  ASSERT_NE(runtime.find(second), nullptr);
  EXPECT_EQ(runtime.find(second)->location.pane_id.value(), 2U);
  EXPECT_TRUE(runtime.status_notice().has_value());
  EXPECT_NE(runtime.status_notice().value_or("").find("Failed to persist session state"),
            std::string::npos);
}

TEST(AgentSessionRuntimeTest, LoadOrRecoverPreservesValidRegistryWhenRestartSaveFails) {
  std::filesystem::path const temp_dir =
      test_support::required_environment_path("TEST_TMPDIR") / "agent-runtime-unwritable-restart";
  std::error_code cleanup_ec;
  std::filesystem::permissions(temp_dir, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, cleanup_ec);
  std::filesystem::remove_all(temp_dir, cleanup_ec);
  std::filesystem::create_directories(temp_dir);
  std::filesystem::path const store_path = temp_dir / "agent_sessions.pb";
  std::unique_ptr<AgentProviderEventChannel> const channel =
      AgentProviderEventChannel::start("/usr/bin/workspace_parent");

  AgentSessionId working_id("unset");
  AgentSessionId idle_id("unset");
  AgentSessionId archived_id("unset");
  {
    AgentSessionRuntime initial =
        AgentSessionRuntime::load(store_path, AgentProviderCommands{}, AgentSessionTimestamp(1000));
    working_id = require_session_id(initial
                                        .prepare_launch(AgentProvider::CODEX,
                                                        location("anonymous:1", 1, temp_dir), true,
                                                        *channel, AgentSessionTimestamp(1100))
                                        .session_id);
    // Identify working_id and enter WORKING via UserPromptSubmit so restart reconciliation
    // transitions it to NEEDS_ACTION/INTERRUPTED rather than discarding an unidentified launch.
    std::string const working_hook =
        R"({"launchId":")" + working_id.value() +
        R"(","provider":"codex","payload":"{\"session_id\":\"codex-working-1\",\"hook_event_name\":\"UserPromptSubmit\"}"})";
    EXPECT_TRUE(
        initial
            .handle_provider_event(
                working_hook, AgentProviderEventRouteContext{
                                  .received_at = AgentSessionTimestamp(1110),
                                  .is_pane_visible = [](std::string_view, PaneId) { return false; },
                                  .resolve_pane_location =
                                      [&](std::string_view, PaneId) {
                                        return location("anonymous:1", 1, temp_dir);
                                      },
                                  .allocate_session_id = {},
                              })
            .state_changed);
    ASSERT_EQ(initial.find(working_id)->state, AgentSessionState::WORKING);

    idle_id = require_session_id(initial
                                     .prepare_launch(AgentProvider::CODEX,
                                                     location("anonymous:1", 2, temp_dir), true,
                                                     *channel, AgentSessionTimestamp(1120))
                                     .session_id);
    std::string const idle_hook =
        R"({"launchId":")" + idle_id.value() +
        R"(","provider":"codex","payload":"{\"session_id\":\"codex-idle-2\",\"hook_event_name\":\"Stop\"}"})";
    EXPECT_TRUE(
        initial
            .handle_provider_event(
                idle_hook, AgentProviderEventRouteContext{
                               .received_at = AgentSessionTimestamp(1130),
                               .is_pane_visible = [](std::string_view, PaneId) { return true; },
                               .resolve_pane_location =
                                   [&](std::string_view, PaneId) {
                                     return location("anonymous:1", 2, temp_dir);
                                   },
                               .allocate_session_id = {},
                           })
            .state_changed);
    ASSERT_EQ(initial.find(idle_id)->state, AgentSessionState::SEEN_IDLE);

    archived_id = require_session_id(initial
                                         .prepare_launch(AgentProvider::CODEX,
                                                         location("anonymous:2", 3, temp_dir), true,
                                                         *channel, AgentSessionTimestamp(1140))
                                         .session_id);
    std::string const archived_hook =
        R"({"launchId":")" + archived_id.value() +
        R"(","provider":"codex","payload":"{\"session_id\":\"codex-arch-3\",\"hook_event_name\":\"Stop\"}"})";
    EXPECT_TRUE(
        initial
            .handle_provider_event(
                archived_hook, AgentProviderEventRouteContext{
                                   .received_at = AgentSessionTimestamp(1150),
                                   .is_pane_visible = [](std::string_view, PaneId) { return true; },
                                   .resolve_pane_location =
                                       [&](std::string_view, PaneId) {
                                         return location("anonymous:2", 3, temp_dir);
                                       },
                                   .allocate_session_id = {},
                               })
            .state_changed);
    EXPECT_EQ(initial.archive_tray("anonymous:2", AgentSessionTimestamp(1160)), 1U);
  }

  // Make the store directory read-only: store_path stays readable, but post-load persist() fails.
  std::filesystem::permissions(
      temp_dir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
      std::filesystem::perm_options::replace);
  struct RestorePermsGuard {
    std::filesystem::path dir;
    ~RestorePermsGuard() {
      std::error_code ignored;
      std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                   std::filesystem::perm_options::replace, ignored);
    }
  } const restore_guard{temp_dir};

  // R11-H3: Restart reconciliation MUST preserve the valid loaded registry & monotonic sequence!
  AgentSessionRuntime reloaded = AgentSessionRuntime::load_or_recover(
      store_path, AgentProviderCommands{}, AgentSessionTimestamp(2000));
  std::filesystem::path backup = store_path;
  backup += ".corrupt";
  EXPECT_FALSE(std::filesystem::exists(backup));
  EXPECT_TRUE(std::filesystem::exists(store_path));

  ASSERT_NE(reloaded.find(working_id), nullptr);
  EXPECT_EQ(reloaded.find(working_id)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(reloaded.find(working_id)->needs_action_reason, AgentNeedsActionReason::INTERRUPTED);
  ASSERT_NE(reloaded.find(idle_id), nullptr);
  EXPECT_EQ(reloaded.find(idle_id)->state, AgentSessionState::SEEN_IDLE);
  ASSERT_NE(reloaded.find(archived_id), nullptr);
  EXPECT_EQ(reloaded.find(archived_id)->state, AgentSessionState::ARCHIVED);
  ASSERT_TRUE(reloaded.status_notice().has_value());
  EXPECT_NE(reloaded.status_notice().value_or("").find("Failed to persist session state"),
            std::string::npos);

  // Next allocated session ID must remain strictly monotonic (agent-4, never colliding with 1..3).
  AgentSessionId const next_id = reloaded.register_cli_launch(
      AgentProvider::CODEX, location("anonymous:1", 4, temp_dir), AgentSessionTimestamp(2100));
  EXPECT_EQ(next_id.value(), "agent-4");
}

}  // namespace
}  // namespace moe::parent
