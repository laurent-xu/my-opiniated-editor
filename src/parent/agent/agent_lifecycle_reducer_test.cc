#include "src/parent/agent/agent_lifecycle_reducer.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <stdexcept>

namespace moe::parent {
namespace {

PaneId pane(PaneId::Value const value) {
  std::optional<PaneId> const id = PaneId::from_value(value);
  if (!id.has_value()) {
    throw std::invalid_argument("invalid pane id");
  }
  return *id;
}

TEST(AgentLifecycleReducerTest, DrivesFullNormalizedLifecycleAcrossEvents) {
  AgentSessionRegistry registry;
  AgentSessionId const id("s1");

  EXPECT_TRUE(apply_agent_lifecycle_event(
      registry, AgentSessionStarted{
                    .registration =
                        AgentSessionRegistration{
                            .id = id,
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
                    .at = AgentSessionTimestamp(10),
                }));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::SEEN_IDLE);

  EXPECT_TRUE(apply_agent_lifecycle_event(
      registry, AgentTurnStarted{.session_id = id, .at = AgentSessionTimestamp(15)}));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::WORKING);

  EXPECT_TRUE(
      apply_agent_lifecycle_event(registry, AgentInputRequired{
                                                .session_id = id,
                                                .reason = AgentNeedsActionReason::PERMISSION,
                                                .at = AgentSessionTimestamp(20),
                                            }));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::NEEDS_ACTION);

  EXPECT_TRUE(apply_agent_lifecycle_event(
      registry, AgentInputResolved{.session_id = id, .at = AgentSessionTimestamp(30)}));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::WORKING);

  EXPECT_TRUE(apply_agent_lifecycle_event(registry, AgentTurnCompleted{
                                                        .session_id = id,
                                                        .outcome = AgentTurnOutcome::COMPLETED,
                                                        .pane_visible = false,
                                                        .at = AgentSessionTimestamp(40),
                                                    }));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::UNREAD_FINISHED);

  EXPECT_TRUE(apply_agent_lifecycle_event(
      registry, AgentTurnStarted{.session_id = id, .at = AgentSessionTimestamp(50)}));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::WORKING);

  EXPECT_TRUE(apply_agent_lifecycle_event(registry, AgentTurnCompleted{
                                                        .session_id = id,
                                                        .outcome = AgentTurnOutcome::FAILED,
                                                        .pane_visible = true,
                                                        .at = AgentSessionTimestamp(60),
                                                    }));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(registry.find(id)->needs_action_reason, AgentNeedsActionReason::RECOVERABLE_FAILURE);
}

TEST(AgentLifecycleReducerTest, SessionEndedRespectsVisibilityAndInputResolvedUpdatesWorkingAge) {
  AgentSessionRegistry registry;
  AgentSessionId const id("s-vis");
  registry.add(
      AgentSessionRegistration{
          .id = id,
          .provider = AgentProvider::CLAUDE_CODE,
          .provider_session_id = ProviderSessionId("cl-vis"),
          .location =
              AgentSessionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "tray 1",
                  .workspace_path = std::filesystem::path("/repo"),
                  .pane_id = pane(1),
              },
      },
      AgentSessionTimestamp(10));

  EXPECT_TRUE(registry.turn_started(id, AgentSessionTimestamp(20)));

  // PostToolUse (AgentInputResolved) while already WORKING refreshes last_activity_at.
  EXPECT_TRUE(apply_agent_lifecycle_event(
      registry, AgentInputResolved{.session_id = id, .at = AgentSessionTimestamp(50)}));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::WORKING);
  EXPECT_EQ(registry.find(id)->last_activity_at, AgentSessionTimestamp(50));

  // SessionEnd while pane is visible enters SEEN_IDLE directly instead of UNREAD_FINISHED.
  EXPECT_TRUE(apply_agent_lifecycle_event(
      registry,
      AgentSessionEnded{.session_id = id, .pane_visible = true, .at = AgentSessionTimestamp(80)}));
  EXPECT_EQ(registry.find(id)->state, AgentSessionState::SEEN_IDLE);
}

}  // namespace
}  // namespace moe::parent
