#include "src/parent/agent/agent_session_registry.h"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace moe::parent {
namespace {

PaneId pane(PaneId::Value const value) {
  std::optional<PaneId> const id = PaneId::from_value(value);
  if (!id.has_value()) {
    throw std::invalid_argument("invalid pane id");
  }
  return *id;
}

AgentSessionRegistration make_registration(std::string const& id, AgentProvider const provider,
                                           std::string const& tray_key,
                                           PaneId::Value const pane_id) {
  return AgentSessionRegistration{
      .id = AgentSessionId(id),
      .provider = provider,
      .provider_session_id = ProviderSessionId("provider-" + id),
      .location =
          AgentSessionLocation{
              .tray_key = tray_key,
              .tray_label = tray_key,
              .workspace_path = std::filesystem::path("/workspace/repo"),
              .pane_id = pane(pane_id),
          },
  };
}

std::vector<std::string> ids_of(std::vector<AgentSession const*> const& sessions) {
  std::vector<std::string> ids;
  ids.reserve(sessions.size());
  for (AgentSession const* const session : sessions) {
    ids.push_back(session->id.value());
  }
  return ids;
}

TEST(AgentSessionRegistryTest, OrdersCategoriesWithPriorityFifoAndSeenStack) {
  AgentSessionRegistry registry;
  registry.add(make_registration("a1", AgentProvider::CODEX, "tray:1", 1),
               AgentSessionTimestamp(10));
  registry.add(make_registration("a2", AgentProvider::CLAUDE_CODE, "tray:1", 2),
               AgentSessionTimestamp(20));
  registry.add(make_registration("b1", AgentProvider::ANTIGRAVITY, "tray:1", 3),
               AgentSessionTimestamp(30));
  registry.add(make_registration("b2", AgentProvider::CODEX, "tray:2", 4),
               AgentSessionTimestamp(40));
  registry.add(make_registration("c1", AgentProvider::CLAUDE_CODE, "tray:2", 5),
               AgentSessionTimestamp(50));
  registry.add(make_registration("d1", AgentProvider::ANTIGRAVITY, "tray:2", 6),
               AgentSessionTimestamp(60));
  registry.add(make_registration("d2", AgentProvider::CODEX, "tray:2", 7),
               AgentSessionTimestamp(70));

  EXPECT_EQ(registry.find(AgentSessionId("c1"))->state, AgentSessionState::SEEN_IDLE);
  EXPECT_TRUE(registry.turn_started(AgentSessionId("c1"), AgentSessionTimestamp(50)));
  EXPECT_TRUE(registry.input_required(AgentSessionId("a1"), AgentNeedsActionReason::PERMISSION,
                                      AgentSessionTimestamp(100)));
  EXPECT_TRUE(registry.input_required(AgentSessionId("a2"), AgentNeedsActionReason::AUTHENTICATION,
                                      AgentSessionTimestamp(110)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("b1"), false, AgentSessionTimestamp(120)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("b2"), false, AgentSessionTimestamp(130)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("d1"), true, AgentSessionTimestamp(140)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("d2"), true, AgentSessionTimestamp(150)));

  EXPECT_EQ(ids_of(registry.ordered_active_sessions()),
            (std::vector<std::string>{"a1", "a2", "b1", "b2", "c1", "d2", "d1"}));

  // Prioritizing a2 and b2 moves them ahead only inside their own category.
  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("a2")));
  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("b2")));
  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("c1")));
  EXPECT_EQ(registry.priority_rank(AgentSessionId("a2")), 1U);
  EXPECT_EQ(registry.priority_rank(AgentSessionId("b2")), 2U);
  EXPECT_EQ(registry.priority_rank(AgentSessionId("c1")), 3U);

  // Moving c1 up to P1 still never jumps ahead of A or B.
  EXPECT_TRUE(registry.move_priority(AgentSessionId("c1"), AgentPriorityDirection::UP));
  EXPECT_TRUE(registry.move_priority(AgentSessionId("c1"), AgentPriorityDirection::UP));
  EXPECT_EQ(registry.priority_rank(AgentSessionId("c1")), 1U);
  EXPECT_EQ(ids_of(registry.ordered_active_sessions()),
            (std::vector<std::string>{"a2", "a1", "b2", "b1", "c1", "d2", "d1"}));

  AgentAttentionCounts const counts = registry.attention_counts();
  EXPECT_EQ(counts,
            (AgentAttentionCounts{.agents = 7U, .working = 1U, .action = 2U, .unread = 2U}));
}

TEST(AgentSessionRegistryTest, SeenVisibilityAcknowledgesOnlyUnreadInExactTrayAndPanes) {
  AgentSessionRegistry registry;
  registry.add(make_registration("s1", AgentProvider::CODEX, "tray:1", 1),
               AgentSessionTimestamp(10));
  registry.add(make_registration("s2", AgentProvider::CLAUDE_CODE, "tray:1", 2),
               AgentSessionTimestamp(20));
  registry.add(make_registration("s3", AgentProvider::ANTIGRAVITY, "tray:2", 3),
               AgentSessionTimestamp(30));

  EXPECT_TRUE(registry.turn_completed(AgentSessionId("s1"), false, AgentSessionTimestamp(100)));
  EXPECT_TRUE(registry.input_required(AgentSessionId("s2"), AgentNeedsActionReason::PERMISSION,
                                      AgentSessionTimestamp(110)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("s3"), false, AgentSessionTimestamp(120)));

  std::array<PaneId, 2> const visible_panes{pane(1), pane(2)};
  EXPECT_EQ(registry.mark_visible_panes("tray:1", visible_panes, AgentSessionTimestamp(200)), 1U);

  // s1 moved B -> D without changing last_activity_at.
  AgentSession const* const s1 = registry.find(AgentSessionId("s1"));
  ASSERT_NE(s1, nullptr);
  EXPECT_EQ(s1->state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(s1->state_entered_at, AgentSessionTimestamp(200));
  EXPECT_EQ(s1->last_activity_at, AgentSessionTimestamp(100));

  // s2 stays in A because viewing A never resolves it.
  EXPECT_EQ(registry.find(AgentSessionId("s2"))->state, AgentSessionState::NEEDS_ACTION);
  // s3 stays in B because it belongs to tray:2.
  EXPECT_EQ(registry.find(AgentSessionId("s3"))->state, AgentSessionState::UNREAD_FINISHED);
}

TEST(AgentSessionRegistryTest, IdleExpiryAndTrayRemovalAndRestartReconciliation) {
  AgentSessionRegistry registry;
  registry.add(make_registration("a", AgentProvider::CODEX, "tray:1", 1),
               AgentSessionTimestamp(10));
  registry.add(make_registration("b", AgentProvider::CLAUDE_CODE, "tray:1", 2),
               AgentSessionTimestamp(10));
  registry.add(make_registration("c", AgentProvider::ANTIGRAVITY, "tray:1", 3),
               AgentSessionTimestamp(10));
  registry.add(make_registration("d_old", AgentProvider::CODEX, "tray:2", 4),
               AgentSessionTimestamp(10));
  registry.add(make_registration("d_fresh", AgentProvider::CLAUDE_CODE, "tray:2", 5),
               AgentSessionTimestamp(10));

  EXPECT_TRUE(registry.turn_started(AgentSessionId("c"), AgentSessionTimestamp(15)));
  EXPECT_TRUE(registry.input_required(AgentSessionId("a"), AgentNeedsActionReason::PERMISSION,
                                      AgentSessionTimestamp(20)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("b"), false, AgentSessionTimestamp(20)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("d_old"), true, AgentSessionTimestamp(20)));
  EXPECT_TRUE(registry.turn_completed(AgentSessionId("d_fresh"), true, AgentSessionTimestamp(500)));

  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("d_old")));

  // Only d_old ages out; A, B, C, and fresh D never silently expire.
  EXPECT_EQ(registry.archive_idle_sessions(AgentIdleExpiry{
                .cutoff = AgentSessionTimestamp(100),
                .archived_at = AgentSessionTimestamp(1000),
            }),
            1U);
  EXPECT_EQ(registry.find(AgentSessionId("d_old"))->state, AgentSessionState::ARCHIVED);
  EXPECT_EQ(registry.find(AgentSessionId("d_old"))->archive_reason,
            AgentArchiveReason::IDLE_EXPIRED);
  EXPECT_FALSE(registry.priority_rank(AgentSessionId("d_old")).has_value());

  // Restart reconciles A and C to A(INTERRUPTED), leaving B and D intact.
  EXPECT_EQ(registry.reconcile_after_restart(AgentSessionTimestamp(2000)), 2U);
  EXPECT_EQ(registry.find(AgentSessionId("a"))->needs_action_reason,
            AgentNeedsActionReason::INTERRUPTED);
  EXPECT_EQ(registry.find(AgentSessionId("c"))->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(registry.find(AgentSessionId("c"))->needs_action_reason,
            AgentNeedsActionReason::INTERRUPTED);
  EXPECT_EQ(registry.find(AgentSessionId("b"))->state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(registry.find(AgentSessionId("d_fresh"))->state, AgentSessionState::SEEN_IDLE);

  // Removing tray:1 archives its sessions.
  EXPECT_EQ(registry.archive_tray_sessions("tray:1", AgentSessionTimestamp(3000)), 3U);
  EXPECT_EQ(registry.find(AgentSessionId("c"))->state, AgentSessionState::ARCHIVED);
  EXPECT_EQ(registry.find(AgentSessionId("c"))->archive_reason, AgentArchiveReason::TRAY_REMOVED);

  // Stale turn_started on an archived session must not un-archive it.
  EXPECT_FALSE(registry.turn_started(AgentSessionId("c"), AgentSessionTimestamp(3500)));
  EXPECT_EQ(registry.find(AgentSessionId("c"))->state, AgentSessionState::ARCHIVED);

  // Resuming puts session into SEEN_IDLE (D).
  EXPECT_TRUE(registry.resume(AgentSessionId("c"), AgentSessionTimestamp(4000)));
  EXPECT_EQ(registry.find(AgentSessionId("c"))->state, AgentSessionState::SEEN_IDLE);
}

TEST(AgentSessionRegistryTest, RejectsInvalidIdentifiers) {
  EXPECT_THROW((void)AgentSessionId(""), std::invalid_argument);
  EXPECT_THROW((void)AgentSessionId("bad\nid"), std::invalid_argument);
  EXPECT_THROW((void)ProviderSessionId(""), std::invalid_argument);
}

TEST(AgentSessionRegistryTest, SanitizesAndUpdatesPromptSnippets) {
  EXPECT_EQ(sanitize_agent_prompt_snippet("   \n\t  "), std::nullopt);
  EXPECT_EQ(sanitize_agent_prompt_snippet("  Fix\tthe\n  failing   test\r\n "),
            "Fix the failing test");
  EXPECT_EQ(sanitize_agent_prompt_snippet("a\x1b[31mb"), "a[31mb");

  std::string const long_prompt(70U, 'x');
  std::optional<std::string> const truncated = sanitize_agent_prompt_snippet(long_prompt);
  EXPECT_EQ(truncated, std::optional<std::string>(std::string(56U, 'x') + "..."));

  // Multi-byte UTF-8 sequence at boundary is never split mid-character.
  std::string utf8_prompt(55U, 'a');
  utf8_prompt.append("\xc3\xa9\xc3\xa9");  // two 2-byte UTF-8 chars (U+00E9)
  std::optional<std::string> const utf8_truncated = sanitize_agent_prompt_snippet(utf8_prompt);
  EXPECT_EQ(utf8_truncated, std::optional<std::string>(std::string(55U, 'a') + "\xc3\xa9..."));

  AgentSessionRegistry registry;
  registry.add(make_registration("s1", AgentProvider::CODEX, "tray:1", 1),
               AgentSessionTimestamp(10));
  EXPECT_TRUE(registry.update_prompt_snippet(AgentSessionId("s1"), "  Refactor\nauth  "));
  EXPECT_EQ(registry.find(AgentSessionId("s1"))->prompt_snippet, "Refactor auth");
  // Identical or blank prompt is a no-op.
  EXPECT_FALSE(registry.update_prompt_snippet(AgentSessionId("s1"), "Refactor auth"));
  EXPECT_FALSE(registry.update_prompt_snippet(AgentSessionId("s1"), "   "));
  EXPECT_EQ(registry.find(AgentSessionId("s1"))->prompt_snippet, "Refactor auth");
}

TEST(AgentSessionRegistryTest, OrdersActiveSessionsByRecencyDescending) {
  AgentSessionRegistry registry;
  registry.add(make_registration("s_action", AgentProvider::CODEX, "tray:1", 1),
               AgentSessionTimestamp(100));
  EXPECT_TRUE(registry.input_required(
      AgentSessionId("s_action"), AgentNeedsActionReason::PERMISSION, AgentSessionTimestamp(200)));

  registry.add(make_registration("s_idle_recent", AgentProvider::CLAUDE_CODE, "tray:2", 2),
               AgentSessionTimestamp(300));
  EXPECT_TRUE(
      registry.record_activity(AgentSessionId("s_idle_recent"), AgentSessionTimestamp(500)));

  registry.add(make_registration("s_working_mid", AgentProvider::ANTIGRAVITY, "tray:3", 3),
               AgentSessionTimestamp(150));
  EXPECT_TRUE(registry.turn_started(AgentSessionId("s_working_mid"), AgentSessionTimestamp(400)));

  std::vector<AgentSession const*> const by_recency = registry.ordered_active_sessions_by_recency();
  ASSERT_EQ(by_recency.size(), 3U);
  EXPECT_EQ(by_recency[0]->id, AgentSessionId("s_idle_recent"));
  EXPECT_EQ(by_recency[1]->id, AgentSessionId("s_working_mid"));
  EXPECT_EQ(by_recency[2]->id, AgentSessionId("s_action"));
}

TEST(AgentSessionRegistryTest, ClosedSessionsSortBelowIdleExcludeCountsAndResume) {
  AgentSessionRegistry registry;
  registry.add(make_registration("s_idle", AgentProvider::CODEX, "tray:1", 1),
               AgentSessionTimestamp(100));
  registry.add(make_registration("s_closed_old", AgentProvider::CLAUDE_CODE, "tray:1", 2),
               AgentSessionTimestamp(110));
  registry.add(make_registration("s_closed_new", AgentProvider::ANTIGRAVITY, "tray:1", 2),
               AgentSessionTimestamp(120));

  EXPECT_TRUE(registry.toggle_priority(AgentSessionId("s_closed_old")));
  EXPECT_TRUE(registry.mark_closed(AgentSessionId("s_closed_old"), AgentSessionTimestamp(200)));
  EXPECT_FALSE(registry.mark_closed(AgentSessionId("s_closed_old"), AgentSessionTimestamp(210)));
  EXPECT_FALSE(registry.priority_rank(AgentSessionId("s_closed_old")).has_value());
  EXPECT_FALSE(registry.toggle_priority(AgentSessionId("s_closed_old")));

  // Closed session does not occupy the pane; live s_closed_new on the same pane is still returned.
  ASSERT_NE(registry.find_active_for_pane("tray:1", pane(2)), nullptr);
  EXPECT_EQ(registry.find_active_for_pane("tray:1", pane(2))->id, AgentSessionId("s_closed_new"));

  EXPECT_TRUE(registry.mark_closed(AgentSessionId("s_closed_new"), AgentSessionTimestamp(300)));
  EXPECT_EQ(registry.find_active_for_pane("tray:1", pane(2)), nullptr);

  // Ordered active sessions place CLOSED below SEEN_IDLE, most recently closed first.
  EXPECT_EQ(ids_of(registry.ordered_active_sessions()),
            (std::vector<std::string>{"s_idle", "s_closed_new", "s_closed_old"}));
  EXPECT_EQ(registry.attention_counts(),
            (AgentAttentionCounts{.agents = 1U, .working = 0U, .action = 0U, .unread = 0U}));

  // Resuming a closed session restores it to SEEN_IDLE.
  EXPECT_TRUE(registry.resume(AgentSessionId("s_closed_old"), AgentSessionTimestamp(400)));
  EXPECT_EQ(registry.find(AgentSessionId("s_closed_old"))->state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(registry.attention_counts().agents, 2U);

  // Old closed sessions expire into ARCHIVED during idle expiry.
  EXPECT_EQ(registry.archive_idle_sessions(AgentIdleExpiry{
                .cutoff = AgentSessionTimestamp(150),
                .archived_at = AgentSessionTimestamp(500),
            }),
            2U);
  EXPECT_EQ(registry.find(AgentSessionId("s_closed_new"))->state, AgentSessionState::ARCHIVED);
  EXPECT_EQ(registry.find(AgentSessionId("s_idle"))->state, AgentSessionState::ARCHIVED);

  // Removing a tray archives CLOSED sessions in that tray too.
  registry.add(make_registration("s_closed_tray", AgentProvider::CODEX, "worktree:/repo/wt", 9),
               AgentSessionTimestamp(600));
  EXPECT_TRUE(registry.mark_closed(AgentSessionId("s_closed_tray"), AgentSessionTimestamp(650)));
  EXPECT_EQ(registry.archive_tray_sessions("worktree:/repo/wt", AgentSessionTimestamp(700)), 1U);
  EXPECT_EQ(registry.find(AgentSessionId("s_closed_tray"))->state, AgentSessionState::ARCHIVED);
  EXPECT_EQ(registry.find(AgentSessionId("s_closed_tray"))->archive_reason,
            AgentArchiveReason::TRAY_REMOVED);
}

}  // namespace
}  // namespace moe::parent
