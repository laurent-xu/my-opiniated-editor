#include "src/parent/agent/agent_session_navigator.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <stdexcept>
#include <string>

namespace moe::parent {
namespace {

PaneId pane(PaneId::Value const value) {
  std::optional<PaneId> const id = PaneId::from_value(value);
  if (!id.has_value()) {
    throw std::invalid_argument("invalid pane id");
  }
  return *id;
}

void add_session(AgentSessionRegistry& registry, std::string const& id, PaneId::Value const pane_id,
                 AgentSessionTimestamp const at) {
  registry.add(
      AgentSessionRegistration{
          .id = AgentSessionId(id),
          .provider = AgentProvider::CODEX,
          .provider_session_id = ProviderSessionId("p-" + id),
          .location =
              AgentSessionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "tray 1",
                  .workspace_path = std::filesystem::path("/repo"),
                  .pane_id = pane(pane_id),
              },
      },
      at);
}

TEST(AgentSessionNavigatorTest, VisitsEligibleSessionsWithWorkingLastWithoutBouncing) {
  AgentSessionRegistry registry;
  add_session(registry, "a1", 1, AgentSessionTimestamp(10));
  add_session(registry, "b1", 2, AgentSessionTimestamp(20));
  add_session(registry, "c1", 3, AgentSessionTimestamp(30));
  add_session(registry, "c2", 4, AgentSessionTimestamp(32));
  add_session(registry, "d1", 5, AgentSessionTimestamp(40));

  EXPECT_TRUE(registry.turn_started(AgentSessionId("c1"), AgentSessionTimestamp(35)));
  EXPECT_TRUE(registry.turn_started(AgentSessionId("c2"), AgentSessionTimestamp(38)));
  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("c2")));
  EXPECT_TRUE(registry.input_required(AgentSessionId("a1"), AgentNeedsActionReason::PERMISSION,
                                      AgentSessionTimestamp(50)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("b1"), false, AgentSessionTimestamp(60)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("d1"), true, AgentSessionTimestamp(70)));

  AgentSessionNavigator navigator;

  // Cycle snapshot: [a1, b1, d1, c2, c1] (Working sessions last, respecting priority within C).
  EXPECT_EQ(navigator.next(registry), AgentSessionId("a1"));
  EXPECT_EQ(navigator.next(registry, AgentSessionId("a1")), AgentSessionId("b1"));

  // Viewing b1 moves it from B -> D, pushing it onto top of D, but cycle does not bounce.
  EXPECT_TRUE(registry.mark_visible(AgentSessionId("b1"), AgentSessionTimestamp(80)));
  EXPECT_EQ(navigator.next(registry, AgentSessionId("b1")), AgentSessionId("d1"));
  EXPECT_EQ(navigator.next(registry, AgentSessionId("d1")), AgentSessionId("c2"));
  EXPECT_EQ(navigator.next(registry, AgentSessionId("c2")), AgentSessionId("c1"));
  EXPECT_EQ(navigator.next(registry, AgentSessionId("c1")), AgentSessionId("a1"));

  // External A event invalidates and rebuilds cycle immediately.
  EXPECT_TRUE(registry.input_required(AgentSessionId("c1"), AgentNeedsActionReason::PERMISSION,
                                      AgentSessionTimestamp(90)));
  navigator.invalidate();
  EXPECT_EQ(navigator.next(registry, AgentSessionId("a1")), AgentSessionId("c1"));
}

TEST(AgentSessionNavigatorTest, VisitsWorkingSessionWhenNoOtherNonWorkingSessionExists) {
  AgentSessionRegistry registry;
  add_session(registry, "c1", 1, AgentSessionTimestamp(10));
  add_session(registry, "d1", 2, AgentSessionTimestamp(20));
  EXPECT_TRUE(registry.turn_started(AgentSessionId("c1"), AgentSessionTimestamp(25)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("d1"), true, AgentSessionTimestamp(30)));

  AgentSessionNavigator navigator;
  EXPECT_EQ(navigator.next(registry, AgentSessionId("d1")), AgentSessionId("c1"));
  EXPECT_EQ(navigator.next(registry, AgentSessionId("c1")), AgentSessionId("d1"));
}

TEST(AgentSessionNavigatorTest, ReturnsNulloptWhenOnlyCurrentOrArchivedSessionsExist) {
  AgentSessionRegistry registry;
  add_session(registry, "c1", 1, AgentSessionTimestamp(10));
  add_session(registry, "archived1", 2, AgentSessionTimestamp(20));
  EXPECT_TRUE(registry.turn_started(AgentSessionId("c1"), AgentSessionTimestamp(25)));
  EXPECT_TRUE(registry.archive(AgentSessionId("archived1"), AgentArchiveReason::EXPLICIT,
                               AgentSessionTimestamp(30)));

  AgentSessionNavigator navigator;
  EXPECT_EQ(navigator.next(registry, AgentSessionId("c1")), std::nullopt);
}

}  // namespace
}  // namespace moe::parent
