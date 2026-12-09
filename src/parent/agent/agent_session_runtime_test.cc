#include "src/parent/agent/agent_session_runtime.h"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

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

  // Prompt-ready pane succeeds.
  AgentLaunchPlan const launched =
      runtime.prepare_launch(AgentProvider::ANTIGRAVITY, location("anonymous:1", 1, temp_dir),
                             /*pane_prompt_ready=*/true, *channel, AgentSessionTimestamp(1200));
  AgentSessionId const launched_id = require_session_id(launched.session_id);
  EXPECT_FALSE(launched.command.empty());

  // Working archive requires confirmation.
  EXPECT_EQ(runtime.request_archive(launched_id, AgentSessionTimestamp(1300)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  EXPECT_EQ(runtime.pending_archive_confirmation(), launched_id);
  AgentArchiveResolution const canceled =
      runtime.resolve_archive_confirmation(/*confirmed=*/false, AgentSessionTimestamp(1350));
  EXPECT_FALSE(canceled.archived);

  // Simulated restart reconciles WORKING -> NEEDS_ACTION(INTERRUPTED).
  AgentSessionRuntime reloaded =
      AgentSessionRuntime::load(store_path, commands, AgentSessionTimestamp(5000));
  AgentSession const* const after_restart = reloaded.find(launched_id);
  ASSERT_NE(after_restart, nullptr);
  EXPECT_EQ(after_restart->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(after_restart->needs_action_reason, AgentNeedsActionReason::INTERRUPTED);

  // Resume without provider session ID records PROVIDER_HISTORY_UNAVAILABLE.
  AgentResumePlan const missing_history = reloaded.prepare_resume(
      launched_id, location("anonymous:1", 1, temp_dir), *channel, AgentSessionTimestamp(5100));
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

  // Visible pane acknowledges B -> D.
  std::array<PaneId, 1> const visible{pane(1)};
  EXPECT_EQ(runtime.report_visible_panes("anonymous:1", visible, AgentSessionTimestamp(1300)), 1U);
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::SEEN_IDLE);

  // Idle session archives immediately without confirmation, then resumes into D.
  EXPECT_EQ(runtime.request_archive(session_id, AgentSessionTimestamp(1400)),
            AgentArchiveOutcome::ARCHIVED);
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::ARCHIVED);

  AgentResumePlan const resumed = runtime.prepare_resume(
      session_id, location("anonymous:1", 2, temp_dir), *channel, AgentSessionTimestamp(1500));
  EXPECT_FALSE(resumed.error.has_value());
  EXPECT_FALSE(resumed.command.empty());
  EXPECT_EQ(runtime.find(session_id)->state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(runtime.find(session_id)->location.pane_id, pane(2));
}

}  // namespace
}  // namespace moe::parent
