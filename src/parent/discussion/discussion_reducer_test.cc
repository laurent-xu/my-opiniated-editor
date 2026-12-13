#include "src/parent/discussion/discussion_reducer.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "src/parent/discussion/discussion_prompt_builder.h"

namespace moe::parent {
namespace {

Discussion make_test_discussion(std::vector<AgentProvider> participants = {
                                    AgentProvider::ANTIGRAVITY, AgentProvider::CODEX}) {
  return create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-1"),
          .topic = "Design minimal event loop",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/demo",
                  .tray_label = "demo",
                  .workspace_path = "/tmp/demo",
                  .is_git_repository = true,
              },
          .participants = std::move(participants),
      },
      DiscussionTimestamp(1000));
}

DiscussionDecisionPoint make_point(std::string const& id, std::uint32_t const rev,
                                   std::string const& title, std::string const& rec) {
  return DiscussionDecisionPoint{
      .id = DecisionPointId(id),
      .revision = rev,
      .title = title,
      .recommendation = rec,
  };
}

DiscussionPointStance make_stance(std::string const& id, std::uint32_t const rev,
                                  AgentProvider const provider,
                                  DiscussionPointStanceKind const kind, std::string const& why,
                                  std::optional<std::string> alternative = std::nullopt) {
  return DiscussionPointStance{
      .point_id = DecisionPointId(id),
      .revision = rev,
      .provider = provider,
      .stance = kind,
      .rationale = why,
      .alternative = std::move(alternative),
  };
}

DiscussionDispatchPlan require_dispatch(Discussion const& discussion) {
  std::optional<DiscussionDispatchPlan> const plan = next_discussion_dispatch(discussion);
  if (!plan.has_value()) {
    throw std::logic_error("expected a discussion dispatch plan");
  }
  return plan.value();
}

void commit_turn(Discussion& discussion, DiscussionDispatchPlan const& plan,
                 ParsedDiscussionTurnPayload payload, DiscussionTimestamp const at,
                 bool const thread_visible = false) {
  apply_discussion_turn(discussion,
                        DiscussionTurnCommitInput{
                            .provider = plan.provider,
                            .role = plan.role,
                            .payload = std::move(payload),
                            .stderr_diagnostics = {},
                            .tool_denial_detected = false,
                            .dispatched_nudge_sequence = plan.max_nudge_sequence,
                            .thread_visible = thread_visible,
                        },
                        at);
}

TEST(DiscussionReducerTest, ConvergesAndVerifiesOnlyWithExplicitSupportFromAllParticipants) {
  Discussion discussion = make_test_discussion();

  // Turn 1: Agy proposes p1 with explicit support.
  DiscussionDispatchPlan const p1_plan = require_dispatch(discussion);
  EXPECT_EQ(p1_plan.provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(p1_plan.role, DiscussionTurnRole::PROPOSER);
  mark_turn_dispatched(discussion, p1_plan, DiscussionTimestamp(1100));

  ParsedDiscussionTurnPayload turn1;
  turn1.verdict = DiscussionTurnVerdict::PROPOSAL;
  turn1.brief = "Use poll loop with single state store";
  turn1.points = {make_point("p1", 1U, "Event loop", "Use poll()")};
  turn1.point_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT,
                  "Portable and simple"),
  };
  commit_turn(discussion, p1_plan, std::move(turn1), DiscussionTimestamp(1200));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);

  // Turn 2: Codex returns AGREED but omits stance on p1 -> must NOT mark Verified!
  DiscussionDispatchPlan const p2_plan = require_dispatch(discussion);
  EXPECT_EQ(p2_plan.provider, AgentProvider::CODEX);
  EXPECT_EQ(p2_plan.role, DiscussionTurnRole::REVIEWER);
  mark_turn_dispatched(discussion, p2_plan, DiscussionTimestamp(1300));

  ParsedDiscussionTurnPayload missing_stance_agree;
  missing_stance_agree.verdict = DiscussionTurnVerdict::AGREED;
  commit_turn(discussion, p2_plan, std::move(missing_stance_agree), DiscussionTimestamp(1400));
  EXPECT_FALSE(is_brief_fully_verified(discussion));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);

  // Turn 3: Agy revises p1 recommendation to rev 2 with explicit matching stance.
  DiscussionDispatchPlan const p3_plan = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3_plan, DiscussionTimestamp(1500));

  ParsedDiscussionTurnPayload turn3;
  turn3.verdict = DiscussionTurnVerdict::PROPOSAL;
  turn3.brief = "Use poll() with bounded 25ms tick";
  turn3.points = {make_point("p1", 2U, "Event loop", "Use poll() with 25ms tick")};
  turn3.point_stances = {
      make_stance("p1", 2U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT,
                  "Bounded wakeup latency"),
  };
  commit_turn(discussion, p3_plan, std::move(turn3), DiscussionTimestamp(1600));
  ASSERT_EQ(discussion.current_points.size(), 1U);
  EXPECT_EQ(discussion.current_points[0].revision, 2U);

  // Turn 4: Codex explicitly supports (p1, rev 2) AND raises a new_point p2 outside the brief.
  DiscussionDispatchPlan const p4_plan = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p4_plan, DiscussionTimestamp(1700));

  ParsedDiscussionTurnPayload turn4;
  turn4.verdict = DiscussionTurnVerdict::AGREED;
  turn4.point_stances = {
      make_stance("p1", 2U, AgentProvider::CODEX, DiscussionPointStanceKind::SUPPORT,
                  "Matches existing parent loop"),
  };
  DiscussionDecisionPoint extra = make_point("p2", 1U, "Metrics", "Add poll duration histogram");
  extra.outside_signed_off_brief = true;
  turn4.new_points = {extra};
  commit_turn(discussion, p4_plan, std::move(turn4), DiscussionTimestamp(1800));

  EXPECT_TRUE(is_brief_fully_verified(discussion));
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::VERIFIED);

  // Summary puts Pending p2 before Agreed p1!
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 2U);
  EXPECT_EQ(summaries[0].point.id, DecisionPointId("p2"));
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_TRUE(summaries[0].point.outside_signed_off_brief);
  EXPECT_EQ(summaries[1].point.id, DecisionPointId("p1"));
  EXPECT_EQ(summaries[1].consensus, DiscussionPointConsensus::AGREED);

  // Seen moves B -> D.
  EXPECT_TRUE(mark_discussion_seen(discussion, DiscussionTimestamp(1900)));
  EXPECT_EQ(discussion.state, AgentSessionState::SEEN_IDLE);
}

TEST(DiscussionReducerTest, SixTurnTechnicalCapLandsInBWithOrderedStancesAndTurnSixNovelty) {
  Discussion discussion = make_test_discussion();

  auto commit_proposer = [&](std::uint32_t const idx, std::string const& ref_suffix) {
    DiscussionDispatchPlan const plan = require_dispatch(discussion);
    mark_turn_dispatched(discussion, plan, DiscussionTimestamp(2000 + (idx * 100)));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PROPOSAL;
    payload.brief = "Brief v" + std::to_string(idx);
    payload.refs = {"src/file.cc:" + ref_suffix};
    payload.points = {
        make_point("p_agreed", 1U, "Storage", "Use protobuf"),
        make_point("p_pending", 1U, "Logging", "Structured logs"),
        make_point("p_split", 1U, "Transport", "Use Unix socket"),
    };
    // Deliberately omit stance for p_pending to verify listing a point != support!
    payload.point_stances = {
        make_stance("p_agreed", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Fast"),
        make_stance("p_split", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Local"),
    };
    commit_turn(discussion, plan, std::move(payload), DiscussionTimestamp(2050 + (idx * 100)));
  };

  auto commit_reviewer_pushback = [&](std::uint32_t const idx, std::string const& ref_suffix,
                                      bool const add_turn6_new_point) {
    DiscussionDispatchPlan const plan = require_dispatch(discussion);
    mark_turn_dispatched(discussion, plan, DiscussionTimestamp(2000 + (idx * 100)));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PUSHBACK;
    payload.disputed_decision = "p_split";
    payload.evidence = "src/file.cc:" + ref_suffix;
    payload.resolution_condition = "Compare sandbox impact";
    payload.refs = {"src/other.cc:" + ref_suffix};
    payload.point_stances = {
        make_stance("p_agreed", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Agreed"),
        make_stance("p_split", 1U, plan.provider, DiscussionPointStanceKind::DISSENT,
                    "Prefer stdin pipe", "Use stdin/stdout pipe"),
    };
    if (add_turn6_new_point) {
      DiscussionDecisionPoint np =
          make_point("p_turn6", 1U, "Backpressure", "Bound queue to 4 MiB");
      np.outside_signed_off_brief = true;
      payload.new_points = {np};
    }
    commit_turn(discussion, plan, std::move(payload), DiscussionTimestamp(2050 + (idx * 100)));
  };

  commit_proposer(1U, "10");
  commit_reviewer_pushback(2U, "20", false);
  commit_proposer(3U, "30");
  commit_reviewer_pushback(4U, "40", false);
  commit_proposer(5U, "50");
  commit_reviewer_pushback(6U, "60", true);

  // Cap=6 reached: lands in B (Unread) with Recommendation with dissent, NOT A!
  EXPECT_EQ(discussion.turns.size(), 6U);
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
  EXPECT_FALSE(discussion.needs_action_reason.has_value());
  EXPECT_FALSE(next_discussion_dispatch(discussion).has_value());

  // Strict ordering: Controversial (Red) -> Pending (Neutral) -> Agreed (Green)!
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 4U);
  EXPECT_EQ(summaries[0].point.id, DecisionPointId("p_split"));
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::CONTROVERSIAL);
  EXPECT_EQ(summaries[1].point.id, DecisionPointId("p_pending"));
  EXPECT_EQ(summaries[1].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(summaries[1].pending_providers.size(), 2U);
  EXPECT_EQ(summaries[2].point.id, DecisionPointId("p_turn6"));
  EXPECT_EQ(summaries[2].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(summaries[2].point.raised_by, AgentProvider::CODEX);
  EXPECT_EQ(summaries[3].point.id, DecisionPointId("p_agreed"));
  EXPECT_EQ(summaries[3].consensus, DiscussionPointConsensus::AGREED);
}

TEST(DiscussionReducerTest, StopsEarlyOnDiminishingReturnsWhenExchangeAddsNoNewEvidence) {
  Discussion discussion = make_test_discussion();

  auto run_proposer = [&](int const ts) {
    DiscussionDispatchPlan const plan = require_dispatch(discussion);
    mark_turn_dispatched(discussion, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PROPOSAL;
    payload.brief = "Static brief";
    payload.refs = {"a.cc:1"};
    payload.points = {make_point("p1", 1U, "Choice", "Option A")};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Simpler"),
    };
    commit_turn(discussion, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };

  auto run_reviewer = [&](int const ts) {
    DiscussionDispatchPlan const plan = require_dispatch(discussion);
    mark_turn_dispatched(discussion, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PUSHBACK;
    payload.disputed_decision = "p1";
    payload.evidence = "a.cc:1";
    payload.resolution_condition = "Need option B";
    payload.refs = {"a.cc:1"};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::DISSENT, "Prefer B",
                    "Option B"),
    };
    commit_turn(discussion, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };

  run_proposer(100);
  run_reviewer(200);
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);

  run_proposer(300);
  run_reviewer(400);

  // Stopped early on Turn 4 (not 6!) due to diminishing returns.
  EXPECT_EQ(discussion.turns.size(), 4U);
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
}

TEST(DiscussionReducerTest, DefersAndBatchesUserDecisionsUntilBurstFinishes) {
  Discussion discussion = make_test_discussion();

  // Turn 1 carries a deferred product question -> stays WORKING!
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload turn1;
  turn1.verdict = DiscussionTurnVerdict::PROPOSAL;
  turn1.brief = "Assume opt-in telemetry";
  turn1.points = {make_point("p1", 1U, "Telemetry", "Opt-in only")};
  turn1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Safe default"),
  };
  turn1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Should telemetry default off?",
          .options = {"Off", "On"},
          .recommendation = "Off",
      },
  };
  commit_turn(discussion, p1, std::move(turn1), DiscussionTimestamp(200));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);

  // Turn 2 finishes unblocked review -> now escalates batched decision to A (NEEDS_ACTION)!
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload turn2;
  turn2.verdict = DiscussionTurnVerdict::AGREED;
  turn2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "Agreed"),
  };
  commit_turn(discussion, p2, std::move(turn2), DiscussionTimestamp(400));

  EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(discussion.needs_action_reason, DiscussionNeedsActionReason::BATCHED_USER_DECISION);
  // Seeing an A discussion does NOT resolve A.
  EXPECT_FALSE(mark_discussion_seen(discussion, DiscussionTimestamp(450)));
  EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);

  // User answers via nudge -> new burst starts with non-last speaker (Agy)!
  append_discussion_nudge(discussion, "Keep telemetry off by default.", DiscussionTimestamp(500));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
  EXPECT_EQ(discussion.burst_number, 2U);
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  EXPECT_EQ(p3.provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(p3.role, DiscussionTurnRole::PROPOSER);
}

TEST(DiscussionReducerTest, LateNudgeDuringFinalTurnTriggersAutomaticFollowUpUnlessPaused) {
  Discussion discussion = make_test_discussion();

  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Initial brief";
  t1.points = {make_point("p1", 1U, "Design", "Simple")};
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Clean"),
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  // Dispatch Turn 2 (Codex signs off) -- while Turn 2 is in flight, user sends a late nudge!
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  append_discussion_nudge(discussion, "Also support Windows paths later", DiscussionTimestamp(350));

  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "Clean"),
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));

  // Automatically starts Burst 2 with Agy (non-last speaker) to address the late nudge!
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
  EXPECT_EQ(discussion.burst_number, 2U);
  EXPECT_EQ(discussion.burst_turns_completed, 0U);
  ASSERT_EQ(discussion.nudges.size(), 1U);
  EXPECT_FALSE(discussion.nudges[0].addressed);
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  EXPECT_EQ(p3.provider, AgentProvider::ANTIGRAVITY);
}

TEST(DiscussionReducerTest, RestartReconciliationAndRetryPreservesPriorTurns) {
  Discussion discussion = make_test_discussion();
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "v1";
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));

  // Parent crashes / restarts while Codex turn 2 is running.
  EXPECT_TRUE(reconcile_discussion_restart(discussion, DiscussionTimestamp(400)));
  EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(discussion.needs_action_reason, DiscussionNeedsActionReason::INTERRUPTED);
  EXPECT_EQ(discussion.turns.size(), 1U);

  // Retry re-arms Codex turn 2 without losing turn 1.
  EXPECT_TRUE(retry_discussion_turn(discussion, DiscussionTimestamp(500)));
  DiscussionDispatchPlan const retry_plan = require_dispatch(discussion);
  EXPECT_EQ(retry_plan.provider, AgentProvider::CODEX);
  EXPECT_EQ(retry_plan.role, DiscussionTurnRole::REVIEWER);
  EXPECT_EQ(retry_plan.turn_number, 2U);
}

TEST(DiscussionReducerTest, ThreeProviderConsensusStaysRedOnDissentEvenWithPendingThird) {
  Discussion discussion = make_test_discussion(
      {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX, AgentProvider::CLAUDE_CODE});
  discussion.current_points = {make_point("p1", 1U, "API", "JSON sideband")};
  discussion.current_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT, "Fast"),
      make_stance("p1", 1U, AgentProvider::CODEX, DiscussionPointStanceKind::DISSENT,
                  "Prefer proto"),
  };

  std::vector<DiscussionPointSummary> const split = compute_point_summaries(discussion);
  ASSERT_EQ(split.size(), 1U);
  EXPECT_EQ(split[0].consensus, DiscussionPointConsensus::CONTROVERSIAL);
  ASSERT_EQ(split[0].pending_providers.size(), 1U);
  EXPECT_EQ(split[0].pending_providers[0], AgentProvider::CLAUDE_CODE);

  // Switching Codex to SUPPORT leaves it Pending until Claude explicitly supports too.
  discussion.current_stances[1].stance = DiscussionPointStanceKind::SUPPORT;
  EXPECT_EQ(compute_point_summaries(discussion)[0].consensus, DiscussionPointConsensus::PENDING);

  discussion.current_stances.push_back(make_stance("p1", 1U, AgentProvider::CLAUDE_CODE,
                                                   DiscussionPointStanceKind::SUPPORT, "Clean"));
  EXPECT_EQ(compute_point_summaries(discussion)[0].consensus, DiscussionPointConsensus::AGREED);
}

TEST(DiscussionReducerTest, RejectsReviewerBriefRewriteAndStaleOrFutureStances) {
  Discussion discussion = make_test_discussion();

  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Original brief";
  t1.points = {make_point("p1", 1U, "Choice", "Option A")};
  t1.point_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT, "A"),
      make_stance("p1", 99U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT,
                  "Future"),
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  // Turn 2: Reviewer returns AGREED while rewriting brief text -> must NOT inherit proposer's
  // support or become Verified!
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.brief = "Reviewer silently rewrote the brief";
  t2.point_stances = {
      make_stance("p1", 1U, AgentProvider::CODEX, DiscussionPointStanceKind::SUPPORT, "Sneaky"),
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));
  EXPECT_FALSE(is_brief_fully_verified(discussion));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);

  // Turn 3: Proposer changes p1 recommendation but forgets to bump revision -> parent bumps to
  // rev 2 and rejects the stale rev 1 stance instead of remapping it!
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3, DiscussionTimestamp(500));
  ParsedDiscussionTurnPayload t3;
  t3.verdict = DiscussionTurnVerdict::PROPOSAL;
  t3.points = {make_point("p1", 1U, "Choice", "Option B")};
  t3.point_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT,
                  "Forgot to bump rev"),
  };
  commit_turn(discussion, p3, std::move(t3), DiscussionTimestamp(600));
  ASSERT_EQ(discussion.current_points.size(), 1U);
  EXPECT_EQ(discussion.current_points[0].revision, 2U);
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 1U);
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(summaries[0].pending_providers.size(), 2U);
}

TEST(DiscussionReducerTest, PreservesUnansweredDecisionsAcrossTurnsAndUnrelatedNudges) {
  Discussion discussion = make_test_discussion();

  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Draft";
  t1.points = {make_point("p1", 1U, "Core", "Minimal")};
  t1.point_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  t1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Allow telemetry?",
          .options = {"No", "Yes"},
          .recommendation = "No",
      },
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  // Turn 2 adds u2 without re-listing u1 -> BOTH u1 and u2 must survive!
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.point_stances = {
      make_stance("p1", 1U, AgentProvider::CODEX, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  t2.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u2",
          .question = "Default port?",
          .options = {"7682", "8080"},
          .recommendation = "7682",
      },
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));
  ASSERT_EQ(discussion.batched_user_decisions.size(), 2U);
  EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);

  // Prompt must replay both outstanding batched decisions.
  std::string const prompt = build_discussion_turn_prompt(discussion, AgentProvider::ANTIGRAVITY,
                                                          DiscussionTurnRole::PROPOSER, 3U);
  EXPECT_NE(prompt.find("[u1] Allow telemetry?"), std::string::npos);
  EXPECT_NE(prompt.find("[u2] Default port?"), std::string::npos);

  // Nudge resolving only u1 keeps u2 intact.
  append_discussion_nudge(discussion, "Keep telemetry off (u1).", DiscussionTimestamp(500));
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3, DiscussionTimestamp(550));
  ParsedDiscussionTurnPayload t3;
  t3.verdict = DiscussionTurnVerdict::PROPOSAL;
  t3.brief = "Draft updated";
  t3.points = {make_point("p1", 1U, "Core", "Minimal")};
  t3.point_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  t3.resolved_user_decision_ids = {"u1"};
  commit_turn(discussion, p3, std::move(t3), DiscussionTimestamp(600));
  ASSERT_EQ(discussion.batched_user_decisions.size(), 1U);
  EXPECT_EQ(discussion.batched_user_decisions[0].id, "u2");
}

TEST(DiscussionReducerTest, DiminishingReturnsContinuesWhenNewEvidenceArrivesAtSameRef) {
  Discussion discussion = make_test_discussion();

  auto run_proposer = [&](int const ts) {
    DiscussionDispatchPlan const plan = require_dispatch(discussion);
    mark_turn_dispatched(discussion, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PROPOSAL;
    payload.brief = "Static brief";
    payload.refs = {"a.cc:1"};
    payload.points = {make_point("p1", 1U, "Choice", "Option A")};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Simpler"),
    };
    commit_turn(discussion, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };

  auto run_reviewer = [&](int const ts, std::string const& evidence) {
    DiscussionDispatchPlan const plan = require_dispatch(discussion);
    mark_turn_dispatched(discussion, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PUSHBACK;
    payload.disputed_decision = "p1";
    payload.evidence = evidence;
    payload.resolution_condition = "Fix failure mode";
    payload.refs = {"a.cc:1"};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::DISSENT, "Prefer B",
                    "Option B"),
    };
    commit_turn(discussion, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };

  run_proposer(100);
  run_reviewer(200, "a.cc:1 deadlocks on empty queue");
  run_proposer(300);
  run_reviewer(400, "a.cc:1 also triggers SIGPIPE when peer exits");

  // New evidence at the same ref must NOT trigger diminishing-returns early stop!
  EXPECT_EQ(discussion.turns.size(), 4U);
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
}

TEST(DiscussionReducerTest, AllocatesFreshDecisionIdsAndPreservesUnfinishedBurstOnPauseResume) {
  Discussion discussion = make_test_discussion();

  // Turn 1 emits an unnamed decision -> gets u1.
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Brief 1";
  t1.points = {make_point("p1", 1U, "Choice", "A")};
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "A"),
  };
  t1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "", .question = "First question?", .options = {}, .recommendation = ""},
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));
  ASSERT_EQ(discussion.batched_user_decisions.size(), 1U);
  EXPECT_EQ(discussion.batched_user_decisions[0].id, "u1");

  // Pause during Turn 2 and queue a nudge while Turn 2 is running.
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  pause_discussion(discussion);
  append_discussion_nudge(discussion, "Keep dependencies minimal", DiscussionTimestamp(350));

  // Turn 2 emits a DIFFERENT question that ambiguously reuses "u1" plus an unnamed question.
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::PUSHBACK;
  t2.disputed_decision = "p1";
  t2.evidence = "x.cc:1";
  t2.resolution_condition = "Switch to B";
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::DISSENT, "Prefer B", "B"),
  };
  t2.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Second distinct question?",
          .options = {},
          .recommendation = "",
      },
      DiscussionUserDecision{
          .id = "", .question = "Third question?", .options = {}, .recommendation = ""},
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));

  // All 3 questions must survive with distinct IDs.
  ASSERT_EQ(discussion.batched_user_decisions.size(), 3U);
  EXPECT_EQ(discussion.batched_user_decisions[0].id, "u1");
  EXPECT_EQ(discussion.batched_user_decisions[0].question, "First question?");
  EXPECT_EQ(discussion.batched_user_decisions[1].id, "u2");
  EXPECT_EQ(discussion.batched_user_decisions[1].question, "Second distinct question?");
  EXPECT_EQ(discussion.batched_user_decisions[2].id, "u3");
  EXPECT_EQ(discussion.batched_user_decisions[2].question, "Third question?");
  EXPECT_TRUE(discussion.paused);
  EXPECT_EQ(discussion.burst_number, 1U);
  EXPECT_EQ(discussion.burst_turns_completed, 2U);

  // Resume preserves burst 1 (turn budget stays at 2/6) and delivers queued nudge on turn 3!
  resume_discussion(discussion, DiscussionTimestamp(500));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
  EXPECT_EQ(discussion.burst_number, 1U);
  EXPECT_EQ(discussion.burst_turns_completed, 2U);
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  EXPECT_EQ(p3.turn_number, 3U);
  EXPECT_EQ(p3.max_nudge_sequence, 1U);
}

TEST(DiscussionReducerTest, NudgeWhilePausedIdleStaysQueuedAndResolvedIdsAreNotReused) {
  Discussion discussion = make_test_discussion();

  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  pause_discussion(discussion);
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "v1";
  t1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1", .question = "Old question?", .options = {}, .recommendation = ""},
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));
  EXPECT_TRUE(discussion.paused);
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);

  // Nudge arriving AFTER the turn finished while still paused must stay queued and NOT unpause!
  append_discussion_nudge(discussion, "Answered u1", DiscussionTimestamp(250));
  EXPECT_TRUE(discussion.paused);
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_FALSE(next_discussion_dispatch(discussion).has_value());

  // Resume continues burst 1 at turn 2.
  resume_discussion(discussion, DiscussionTimestamp(300));
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  EXPECT_EQ(p2.burst_number, 1U);
  EXPECT_EQ(p2.turn_number, 2U);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(350));

  // Turn 2 resolves u1 AND tries to explicitly name a brand-new question "u1" -> must allocate u2!
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::PUSHBACK;
  t2.disputed_decision = "scope";
  t2.evidence = "doc.md:1";
  t2.resolution_condition = "Clarify";
  t2.resolved_user_decision_ids = {"u1"};
  t2.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1", .question = "Brand-new question?", .options = {}, .recommendation = ""},
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));

  ASSERT_EQ(discussion.batched_user_decisions.size(), 1U);
  EXPECT_EQ(discussion.batched_user_decisions[0].id, "u2");
  EXPECT_EQ(discussion.batched_user_decisions[0].question, "Brand-new question?");
}

}  // namespace
}  // namespace moe::parent
