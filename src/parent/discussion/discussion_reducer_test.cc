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
          .mode = DiscussionMode::ITERATIVE,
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
                 bool const tool_denial_detected = false) {
  EXPECT_TRUE(apply_discussion_turn(discussion,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = plan.attempt_id,
                                        .provider = plan.provider,
                                        .role = plan.role,
                                        .payload = std::move(payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = tool_denial_detected,
                                        .dispatched_nudge_sequence = plan.max_nudge_sequence,
                                    },
                                    at));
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

  // Stale summary_revision is ignored; exact summary_revision moves B -> D.
  EXPECT_FALSE(mark_discussion_seen(discussion, discussion.summary_revision - 1U,
                                    DiscussionTimestamp(1890)));
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_TRUE(
      mark_discussion_seen(discussion, discussion.summary_revision, DiscussionTimestamp(1900)));
  EXPECT_EQ(discussion.state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(discussion.last_seen_summary_revision, discussion.summary_revision);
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

  // R4-H4: Archiving and reopening genuine capped dissent with pending points preserves
  // RECOMMENDATION_WITH_DISSENT and all point classifications!
  archive_discussion(discussion, DiscussionTimestamp(3000));
  EXPECT_TRUE(discussion.settled_before_archive);
  ASSERT_TRUE(reopen_archived_discussion(discussion, DiscussionTimestamp(3100)));
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
  std::vector<DiscussionPointSummary> const reopened_summaries =
      compute_point_summaries(discussion);
  ASSERT_EQ(reopened_summaries.size(), 4U);
  EXPECT_EQ(reopened_summaries[0].consensus, DiscussionPointConsensus::CONTROVERSIAL);
  EXPECT_EQ(reopened_summaries[1].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(reopened_summaries[2].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(reopened_summaries[3].consensus, DiscussionPointConsensus::AGREED);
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
  EXPECT_FALSE(
      mark_discussion_seen(discussion, discussion.summary_revision, DiscussionTimestamp(450)));
  EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);

  // User answers u1 via explicit answered_decision_ids -> u1 closes and new burst starts!
  append_discussion_nudge(discussion, "Keep telemetry off by default.", DiscussionTimestamp(500),
                          {"u1"});
  EXPECT_TRUE(discussion.batched_user_decisions.empty());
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

TEST(DiscussionReducerTest, RejectsNonTwoParticipantV1AndScalesConsensusMathToThree) {
  EXPECT_THROW(static_cast<void>(make_test_discussion({AgentProvider::CODEX})),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(make_test_discussion(
                   {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX, AgentProvider::CLAUDE_CODE})),
               std::invalid_argument);

  // Claude is valid as one of two v1 participants.
  Discussion claude_pair =
      make_test_discussion({AgentProvider::ANTIGRAVITY, AgentProvider::CLAUDE_CODE});
  EXPECT_EQ(claude_pair.participants.size(), 2U);

  // Consensus aggregation itself scales cleanly when a third provider is present.
  Discussion discussion = make_test_discussion();
  discussion.participants.push_back(AgentProvider::CLAUDE_CODE);
  discussion.brief_revision = 1U;
  discussion.current_points = {make_point("p1", 1U, "API", "JSON sideband")};
  DiscussionPointStance s1 =
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT, "Fast");
  s1.brief_revision = 1U;
  DiscussionPointStance s2 = make_stance("p1", 1U, AgentProvider::CODEX,
                                         DiscussionPointStanceKind::DISSENT, "Prefer proto");
  s2.brief_revision = 1U;
  discussion.current_stances = {s1, s2};

  std::vector<DiscussionPointSummary> const split = compute_point_summaries(discussion);
  ASSERT_EQ(split.size(), 1U);
  EXPECT_EQ(split[0].consensus, DiscussionPointConsensus::CONTROVERSIAL);
  ASSERT_EQ(split[0].pending_providers.size(), 1U);
  EXPECT_EQ(split[0].pending_providers[0], AgentProvider::CLAUDE_CODE);

  // Switching Codex to SUPPORT leaves it Pending until Claude explicitly supports too.
  discussion.current_stances[1].stance = DiscussionPointStanceKind::SUPPORT;
  EXPECT_EQ(compute_point_summaries(discussion)[0].consensus, DiscussionPointConsensus::PENDING);

  DiscussionPointStance s3 = make_stance("p1", 1U, AgentProvider::CLAUDE_CODE,
                                         DiscussionPointStanceKind::SUPPORT, "Clean");
  s3.brief_revision = 1U;
  discussion.current_stances.push_back(s3);
  EXPECT_EQ(compute_point_summaries(discussion)[0].consensus, DiscussionPointConsensus::AGREED);
}

TEST(DiscussionReducerTest, RejectsReviewerBriefRewriteAndPreservesOriginalProposalAndDissent) {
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

  // M1: Reviewer returning AGREED while rewriting brief text -> rejected by dispatch validator,
  // AND even if applied directly, NEVER overwrites canonical brief or becomes Verified!
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.brief = "Reviewer silently rewrote the brief";
  t2.points = {make_point("p1", 2U, "Choice", "Option B")};
  t2.point_stances = {
      make_stance("p1", 1U, AgentProvider::CODEX, DiscussionPointStanceKind::SUPPORT, "Sneaky"),
  };
  EXPECT_TRUE(validate_turn_payload_for_dispatch(discussion, p2.role, t2).has_value());
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));
  EXPECT_EQ(discussion.current_brief, "Original brief");
  ASSERT_EQ(discussion.current_points.size(), 1U);
  EXPECT_EQ(discussion.current_points[0].recommendation, "Option A");
  EXPECT_EQ(discussion.current_points[0].revision, 1U);
  EXPECT_FALSE(is_brief_fully_verified(discussion));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);

  // Turn 3: Proposer changes p1 recommendation but forgets to bump revision -> dispatch validator
  // catches it, AND reducer bumps to rev 2 and rejects stale rev 1 stance without remapping!
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3, DiscussionTimestamp(500));
  ParsedDiscussionTurnPayload t3;
  t3.verdict = DiscussionTurnVerdict::PROPOSAL;
  t3.points = {make_point("p1", 1U, "Choice", "Option B")};
  t3.point_stances = {
      make_stance("p1", 1U, AgentProvider::ANTIGRAVITY, DiscussionPointStanceKind::SUPPORT,
                  "Forgot to bump rev"),
  };
  EXPECT_TRUE(validate_turn_payload_for_dispatch(discussion, p3.role, t3).has_value());
  commit_turn(discussion, p3, std::move(t3), DiscussionTimestamp(600));
  ASSERT_EQ(discussion.current_points.size(), 1U);
  EXPECT_EQ(discussion.current_points[0].revision, 2U);
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 1U);
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(summaries[0].pending_providers.size(), 2U);
}

TEST(DiscussionReducerTest, PreservesUnansweredDecisionsAndRequiresUserOwnedAnswerIds) {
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

  // Turn 2 adds u2 without re-listing u1 -> BOTH u1 and u2 survive and prevent Verified!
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
  EXPECT_FALSE(is_brief_fully_verified(discussion));

  // Prompt must replay both outstanding batched decisions.
  std::string const prompt = build_discussion_turn_prompt(discussion, AgentProvider::ANTIGRAVITY,
                                                          DiscussionTurnRole::PROPOSER, 3U);
  EXPECT_NE(prompt.find("[u1] Allow telemetry?"), std::string::npos);
  EXPECT_NE(prompt.find("[u2] Default port?"), std::string::npos);

  // M5: Free-text nudge WITHOUT answered_decision_ids closes NEITHER u1 nor u2!
  append_discussion_nudge(discussion, "Also check memory footprint.", DiscussionTimestamp(450));
  ASSERT_EQ(discussion.batched_user_decisions.size(), 2U);

  // Explicit user answer for u1 closes ONLY u1; u2 remains open!
  append_discussion_nudge(discussion, "Keep telemetry off.", DiscussionTimestamp(500), {"u1"});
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

  // Nudge arriving AFTER the turn finished while still paused closes u1 (user-owned) and stays
  // paused without unpausing!
  append_discussion_nudge(discussion, "Answered u1", DiscussionTimestamp(250), {"u1"});
  EXPECT_TRUE(discussion.batched_user_decisions.empty());
  EXPECT_TRUE(discussion.paused);
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_FALSE(next_discussion_dispatch(discussion).has_value());

  // Resume continues burst 1 at turn 2.
  resume_discussion(discussion, DiscussionTimestamp(300));
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  EXPECT_EQ(p2.burst_number, 1U);
  EXPECT_EQ(p2.turn_number, 2U);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(350));

  // Turn 2 tries to explicitly name a brand-new question "u1" -> historical ID is NOT reused -> u2!
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::PUSHBACK;
  t2.disputed_decision = "scope";
  t2.evidence = "doc.md:1";
  t2.resolution_condition = "Clarify";
  t2.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1", .question = "Brand-new question?", .options = {}, .recommendation = ""},
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));

  ASSERT_EQ(discussion.batched_user_decisions.size(), 1U);
  EXPECT_EQ(discussion.batched_user_decisions[0].id, "u2");
  EXPECT_EQ(discussion.batched_user_decisions[0].question, "Brand-new question?");
}

TEST(DiscussionReducerTest, MaterialBriefOrNudgeInvalidatesSupportAndZeroPointsCannotVerify) {
  // M3: Zero-point brief (even with an outside_signed_off_brief point) must NOT verify!
  Discussion empty_points = make_test_discussion();
  DiscussionDispatchPlan const ep1 = require_dispatch(empty_points);
  mark_turn_dispatched(empty_points, ep1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload et1;
  et1.verdict = DiscussionTurnVerdict::PROPOSAL;
  et1.brief = "Substantive brief with no in-brief points";
  DiscussionDecisionPoint outside = make_point("p_ext", 1U, "Future", "Defer");
  outside.outside_signed_off_brief = true;
  et1.new_points = {outside};
  EXPECT_TRUE(validate_turn_payload_for_dispatch(empty_points, ep1.role, et1).has_value());
  commit_turn(empty_points, ep1, std::move(et1), DiscussionTimestamp(150));

  DiscussionDispatchPlan const ep2 = require_dispatch(empty_points);
  mark_turn_dispatched(empty_points, ep2, DiscussionTimestamp(200));
  ParsedDiscussionTurnPayload et2;
  et2.verdict = DiscussionTurnVerdict::AGREED;
  commit_turn(empty_points, ep2, std::move(et2), DiscussionTimestamp(250));
  EXPECT_FALSE(is_brief_fully_verified(empty_points));

  // M3: Verify brief v1, then nudge + cancel -> MUST NOT remain Verified!
  Discussion discussion = make_test_discussion();
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Draft";
  t1.working_assumptions = {"No telemetry"};
  t1.points = {
      make_point("p1", 1U, "Core", "Simple"),
      make_point("p2", 1U, "Store", "Protobuf"),
  };
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
      make_stance("p2", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
      make_stance("p2", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));
  ASSERT_TRUE(is_brief_fully_verified(discussion));

  // User nudges -> immediately invalidates Verified even if Turn 3 is canceled!
  append_discussion_nudge(discussion, "Add mandatory telemetry", DiscussionTimestamp(500));
  EXPECT_FALSE(is_brief_fully_verified(discussion));
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3, DiscussionTimestamp(550));
  cancel_active_discussion_turn(discussion, DiscussionTimestamp(600));
  EXPECT_FALSE(is_brief_fully_verified(discussion));
  EXPECT_NE(discussion.resolution_status, DiscussionResolutionStatus::VERIFIED);

  // Resume, proposer updates brief text without emitting new stances -> old Turn 1/2 stances are
  // invalidated by brief_revision bump so Reviewer AGREED without fresh stances CANNOT verify!
  resume_discussion(discussion, DiscussionTimestamp(650));
  DiscussionDispatchPlan const p3_retry = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3_retry, DiscussionTimestamp(700));
  ParsedDiscussionTurnPayload t3;
  t3.verdict = DiscussionTurnVerdict::PROPOSAL;
  t3.brief = "Draft with mandatory telemetry";
  t3.points = {
      make_point("p1", 1U, "Core", "Simple"),
      make_point("p2", 1U, "Store", "Protobuf"),
  };
  commit_turn(discussion, p3_retry, std::move(t3), DiscussionTimestamp(750));

  DiscussionDispatchPlan const p4 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p4, DiscussionTimestamp(800));
  ParsedDiscussionTurnPayload t4;
  t4.verdict = DiscussionTurnVerdict::AGREED;
  commit_turn(discussion, p4, std::move(t4), DiscussionTimestamp(850));
  EXPECT_FALSE(is_brief_fully_verified(discussion));
  EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
}

TEST(DiscussionReducerTest, IsolatedPointEditPreservesUnaffectedPointSupport) {
  Discussion discussion = make_test_discussion();
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Stable brief";
  t1.points = {
      make_point("p1", 1U, "Storage", "Protobuf"),
      make_point("p2", 1U, "Timeout", "30s"),
  };
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Simple"),
      make_stance("p2", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Short"),
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::PUSHBACK;
  t2.disputed_decision = "p2";
  t2.evidence = "runner.cc:1";
  t2.resolution_condition = "Raise timeout to 180s";
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "Agreed"),
      make_stance("p2", 1U, p2.provider, DiscussionPointStanceKind::DISSENT, "Too short", "180s"),
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));

  // Turn 3 revises ONLY p2 (brief and working_assumptions unchanged) -> p1 stays Agreed!
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3, DiscussionTimestamp(500));
  ParsedDiscussionTurnPayload t3;
  t3.verdict = DiscussionTurnVerdict::PROPOSAL;
  t3.brief = "Stable brief";
  t3.points = {
      make_point("p1", 1U, "Storage", "Protobuf"),
      make_point("p2", 2U, "Timeout", "180s"),
  };
  t3.point_stances = {
      make_stance("p2", 2U, p3.provider, DiscussionPointStanceKind::SUPPORT, "Updated"),
  };
  commit_turn(discussion, p3, std::move(t3), DiscussionTimestamp(600));

  std::vector<DiscussionPointSummary> const mid = compute_point_summaries(discussion);
  ASSERT_EQ(mid.size(), 2U);
  EXPECT_EQ(mid[0].point.id, DecisionPointId("p2"));
  EXPECT_EQ(mid[0].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(mid[1].point.id, DecisionPointId("p1"));
  EXPECT_EQ(mid[1].consensus, DiscussionPointConsensus::AGREED);
}

TEST(DiscussionReducerTest, PromptReplaysTrailStancesAndExplicitEmptyClearsStaleEntries) {
  Discussion discussion = make_test_discussion();
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Initial";
  t1.has_working_assumptions = true;
  t1.working_assumptions = {"Temporary assumption"};
  t1.points = {make_point("p1", 1U, "Transport", "Unix socket")};
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Local only"),
  };
  t1.has_trail = true;
  t1.trail = {
      DiscussionTrailItem{
          .title = "Transport choice",
          .attribution = "Agy",
          .summary = "Proposed Unix socket",
          .source_turns = {1U},
      },
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  // Turn 2 reviewer prompt MUST contain the curated trail and current stance rationale!
  std::string const reviewer_prompt = build_discussion_turn_prompt(
      discussion, AgentProvider::CODEX, DiscussionTurnRole::REVIEWER, 2U);
  EXPECT_NE(reviewer_prompt.find("Proposed Unix socket"), std::string::npos);
  EXPECT_NE(reviewer_prompt.find("Local only"), std::string::npos);

  // Turn 2 reviewer dissents with an alternative AND explicitly clears the trail with empty array.
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::PUSHBACK;
  t2.disputed_decision = "p1";
  t2.evidence = "ipc.cc:10";
  t2.resolution_condition = "Use pipe";
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::DISSENT, "Simpler", "Use pipe"),
  };
  t2.has_trail = true;
  t2.trail = {};
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));
  EXPECT_TRUE(discussion.curated_trail.empty());

  // Turn 3 proposer prompt MUST replay the reviewer's structured alternative!
  std::string const proposer_prompt = build_discussion_turn_prompt(
      discussion, AgentProvider::ANTIGRAVITY, DiscussionTurnRole::PROPOSER, 3U);
  EXPECT_NE(proposer_prompt.find("[alternative: Use pipe]"), std::string::npos);

  // Explicit empty working_assumptions clears stale assumptions.
  DiscussionDispatchPlan const p3 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p3, DiscussionTimestamp(500));
  ParsedDiscussionTurnPayload t3;
  t3.verdict = DiscussionTurnVerdict::PROPOSAL;
  t3.brief = "Initial";
  t3.has_working_assumptions = true;
  t3.working_assumptions = {};
  t3.points = {make_point("p1", 1U, "Transport", "Unix socket")};
  commit_turn(discussion, p3, std::move(t3), DiscussionTimestamp(600));
  EXPECT_TRUE(discussion.working_assumptions.empty());
}

TEST(DiscussionReducerTest, HardBlockProcessesLateNudgeAndKeepsDenialRetryable) {
  // M6 case 1: User nudge arrives while reviewer is running and returns product hard_blocked ->
  // must dispatch follow-up burst instead of stranding the user's answer!
  Discussion d1 = make_test_discussion();
  DiscussionDispatchPlan const p1 = require_dispatch(d1);
  mark_turn_dispatched(d1, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Draft";
  t1.points = {make_point("p1", 1U, "Mode", "A or B")};
  commit_turn(d1, p1, std::move(t1), DiscussionTimestamp(200));

  DiscussionDispatchPlan const p2 = require_dispatch(d1);
  mark_turn_dispatched(d1, p2, DiscussionTimestamp(300));
  append_discussion_nudge(d1, "Choose B", DiscussionTimestamp(350));

  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::PUSHBACK;
  t2.hard_blocked = true;
  t2.hard_block_kind = DiscussionHardBlockKind::USER_DECISION;
  t2.hard_block_reason = "Blocked until A or B is chosen";
  commit_turn(d1, p2, std::move(t2), DiscussionTimestamp(400));
  EXPECT_EQ(d1.state, AgentSessionState::WORKING);
  EXPECT_EQ(d1.burst_number, 2U);
  EXPECT_TRUE(next_discussion_dispatch(d1).has_value());

  // M6 case 2: Soft permission denial + hard_blocked with zero user decisions -> retryable
  // BLOCKING_TOOL_DENIAL without consuming Turn 1!
  Discussion d2 = make_test_discussion();
  DiscussionDispatchPlan const q1 = require_dispatch(d2);
  mark_turn_dispatched(d2, q1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload qt1;
  qt1.verdict = DiscussionTurnVerdict::PUSHBACK;
  qt1.hard_blocked = true;
  qt1.hard_block_reason = "Read permission denied";
  commit_turn(d2, q1, std::move(qt1), DiscussionTimestamp(200), /*tool_denial_detected=*/true);
  EXPECT_EQ(d2.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(d2.resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
  EXPECT_EQ(d2.needs_action_reason, DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL);
  EXPECT_TRUE(d2.turns.empty());
  EXPECT_EQ(d2.burst_turns_completed, 0U);
  EXPECT_TRUE(retry_discussion_turn(d2, DiscussionTimestamp(300)));
  DiscussionDispatchPlan const q1_retry = require_dispatch(d2);
  EXPECT_EQ(q1_retry.role, DiscussionTurnRole::PROPOSER);
  EXPECT_EQ(q1_retry.turn_number, 1U);
  EXPECT_NE(q1_retry.attempt_id, q1.attempt_id);
}

TEST(DiscussionReducerTest, SymmetricDiminishingReturnsAndPauseOnCompletedBurst) {
  // P5: New proposer evidence at same ref prevents premature early stop!
  Discussion d_prog = make_test_discussion();
  auto run_prop = [&](int const ts, std::string const& brief, std::optional<std::string> evidence) {
    DiscussionDispatchPlan const plan = require_dispatch(d_prog);
    mark_turn_dispatched(d_prog, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PROPOSAL;
    payload.brief = brief;
    payload.evidence = std::move(evidence);
    payload.refs = {"a.cc:1"};
    payload.points = {make_point("p1", 1U, "Choice", "Option A")};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Simpler"),
    };
    commit_turn(d_prog, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };
  auto run_rev = [&](int const ts) {
    DiscussionDispatchPlan const plan = require_dispatch(d_prog);
    mark_turn_dispatched(d_prog, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PUSHBACK;
    payload.disputed_decision = "p1";
    payload.evidence = "a.cc:1";
    payload.resolution_condition = "Switch to B";
    payload.refs = {"a.cc:1"};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::DISSENT, "Prefer B",
                    "Option B"),
    };
    commit_turn(d_prog, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };
  run_prop(100, "Brief v1", "Initial benchmark");
  run_rev(200);
  run_prop(300, "Brief v1", "New lock-contention trace at a.cc:1");
  run_rev(400);
  EXPECT_EQ(d_prog.state, AgentSessionState::WORKING);

  // P5: Trivial brief rewording without new points/evidence/alternatives DOES stop early!
  Discussion d_reword = make_test_discussion();
  auto rw_prop = [&](int const ts, std::string const& brief) {
    DiscussionDispatchPlan const plan = require_dispatch(d_reword);
    mark_turn_dispatched(d_reword, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PROPOSAL;
    payload.brief = brief;
    payload.refs = {"a.cc:1"};
    payload.points = {make_point("p1", 1U, "Choice", "Option A")};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::SUPPORT, "Simpler"),
    };
    commit_turn(d_reword, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };
  auto rw_rev = [&](int const ts) {
    DiscussionDispatchPlan const plan = require_dispatch(d_reword);
    mark_turn_dispatched(d_reword, plan, DiscussionTimestamp(ts));
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PUSHBACK;
    payload.disputed_decision = "p1";
    payload.evidence = "a.cc:1";
    payload.resolution_condition = "Switch to B";
    payload.refs = {"a.cc:1"};
    payload.point_stances = {
        make_stance("p1", 1U, plan.provider, DiscussionPointStanceKind::DISSENT, "Prefer B",
                    "Option B"),
    };
    commit_turn(d_reword, plan, std::move(payload), DiscussionTimestamp(ts + 10));
  };
  rw_prop(100, "Use Option A.");
  rw_rev(200);
  rw_prop(300, "We should still use Option A.");
  rw_rev(400);
  EXPECT_EQ(d_reword.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(d_reword.resolution_status, DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);

  // P6: Pausing between turns moves WORKING -> SEEN_IDLE while preserving burst_in_progress;
  // pausing while reviewer finishes with batched decision must NOT reopen burst on resume!
  Discussion d_pause = make_test_discussion();
  DiscussionDispatchPlan const pp1 = require_dispatch(d_pause);
  mark_turn_dispatched(d_pause, pp1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload pt1;
  pt1.verdict = DiscussionTurnVerdict::PROPOSAL;
  pt1.brief = "Draft";
  pt1.points = {make_point("p1", 1U, "Core", "Minimal")};
  pt1.point_stances = {
      make_stance("p1", 1U, pp1.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  pt1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1", .question = "Telemetry?", .options = {"No", "Yes"}, .recommendation = "No"},
  };
  commit_turn(d_pause, pp1, std::move(pt1), DiscussionTimestamp(200));

  // Pause between turns (no active turn).
  pause_discussion(d_pause);
  EXPECT_EQ(d_pause.state, AgentSessionState::SEEN_IDLE);
  EXPECT_TRUE(d_pause.burst_in_progress);

  // Resume continues burst 1; pause while reviewer completes sign-off with batched u1.
  resume_discussion(d_pause, DiscussionTimestamp(250));
  DiscussionDispatchPlan const pp2 = require_dispatch(d_pause);
  mark_turn_dispatched(d_pause, pp2, DiscussionTimestamp(300));
  pause_discussion(d_pause);
  ParsedDiscussionTurnPayload pt2;
  pt2.verdict = DiscussionTurnVerdict::AGREED;
  pt2.point_stances = {
      make_stance("p1", 1U, pp2.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
  };
  commit_turn(d_pause, pp2, std::move(pt2), DiscussionTimestamp(400));
  EXPECT_EQ(d_pause.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_FALSE(d_pause.burst_in_progress);

  // Resuming after burst completed without user answer must NOT restart WORKING!
  resume_discussion(d_pause, DiscussionTimestamp(500));
  EXPECT_EQ(d_pause.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_FALSE(next_discussion_dispatch(d_pause).has_value());
}

TEST(DiscussionReducerTest,
     TurnSixReviewerAlternativeKeepsOriginalPointRedAndInFlightNudgeCannotCloseNewDecision) {
  // M1 Turn-6 scenario: Proposer recommends A (rev 1); Reviewer dissents on A and tries to
  // supply B (rev 2) in `points` on turn 6. Original A must survive as Red (Controversial), NOT
  // be silently overwritten by B!
  Discussion discussion = make_test_discussion();
  discussion.burst_turns_completed = 4U;  // Start at turn 5 of burst 1.

  DiscussionDispatchPlan const p5 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p5, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t5;
  t5.verdict = DiscussionTurnVerdict::PROPOSAL;
  t5.brief = "Keep A";
  t5.points = {make_point("p1", 1U, "Design", "Recommend A")};
  t5.point_stances = {
      make_stance("p1", 1U, p5.provider, DiscussionPointStanceKind::SUPPORT, "Simpler"),
  };
  commit_turn(discussion, p5, std::move(t5), DiscussionTimestamp(200));

  DiscussionDispatchPlan const p6 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p6, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t6;
  t6.verdict = DiscussionTurnVerdict::PUSHBACK;
  t6.disputed_decision = "p1";
  t6.evidence = "src/core.cc:10";
  t6.resolution_condition = "Adopt B";
  t6.point_stances = {
      make_stance("p1", 1U, p6.provider, DiscussionPointStanceKind::DISSENT, "Prefer B",
                  "Recommend B"),
  };
  commit_turn(discussion, p6, std::move(t6), DiscussionTimestamp(400));

  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 1U);
  EXPECT_EQ(summaries[0].point.recommendation, "Recommend A");
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::CONTROVERSIAL);
  ASSERT_EQ(summaries[0].stances.size(), 2U);
  EXPECT_EQ(summaries[0].stances[1].alternative, "Recommend B");
  std::vector<AgentProvider> const alt_pending =
      compute_alternative_pending_providers(discussion, summaries[0], summaries[0].stances[1]);
  EXPECT_EQ(alt_pending, std::vector<AgentProvider>{AgentProvider::ANTIGRAVITY});
  EXPECT_TRUE(
      compute_alternative_pending_providers(discussion, summaries[0], summaries[0].stances[0])
          .empty());

  // M5 commit-time sequence check: nudge #1 arrives while Turn 1 is in flight generating unseen
  // question u1 -> u1 records commit-time raised_at_nudge_sequence == 1, so nudge #1 CANNOT have
  // answered u1 even if it preemptively listed "u1"!
  Discussion d_race = make_test_discussion();
  DiscussionDispatchPlan const r1 = require_dispatch(d_race);
  mark_turn_dispatched(d_race, r1, DiscussionTimestamp(100));
  append_discussion_nudge(d_race, "Preemptive answer", DiscussionTimestamp(150), {"u1"});
  ParsedDiscussionTurnPayload rt1;
  rt1.verdict = DiscussionTurnVerdict::PROPOSAL;
  rt1.brief = "Draft";
  rt1.points = {make_point("p1", 1U, "Core", "Minimal")};
  rt1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1", .question = "New unseen question?", .options = {}, .recommendation = ""},
  };
  commit_turn(d_race, r1, std::move(rt1), DiscussionTimestamp(200));
  ASSERT_EQ(d_race.batched_user_decisions.size(), 1U);
  EXPECT_EQ(d_race.batched_user_decisions[0].raised_at_nudge_sequence, 1U);

  // Reviewer dispatched AFTER nudge #1 arrived during Turn 1 cannot finalize the old Turn 1 brief
  // before a proposer turn incorporates nudge #1.
  DiscussionDispatchPlan const r2 = require_dispatch(d_race);
  EXPECT_EQ(r2.max_nudge_sequence, 1U);
  mark_turn_dispatched(d_race, r2, DiscussionTimestamp(250));
  ParsedDiscussionTurnPayload rt2;
  rt2.verdict = DiscussionTurnVerdict::AGREED;
  rt2.point_stances = {
      make_stance("p1", 1U, r2.provider, DiscussionPointStanceKind::SUPPORT, "Old brief ok"),
  };
  commit_turn(d_race, r2, std::move(rt2), DiscussionTimestamp(300));
  EXPECT_FALSE(is_brief_fully_verified(d_race));
  EXPECT_EQ(d_race.state, AgentSessionState::WORKING);
  EXPECT_EQ(d_race.burst_number, 1U);
  EXPECT_EQ(d_race.burst_turns_completed, 2U);
}

TEST(DiscussionReducerTest, ActiveAttemptIdBlocksStaleResultsAfterArchiveCancelAndRestart) {
  // M7 case 1: Late completion after archive MUST be ignored and never resurrect the discussion!
  Discussion archived = make_test_discussion();
  DiscussionDispatchPlan const a1 = require_dispatch(archived);
  mark_turn_dispatched(archived, a1, DiscussionTimestamp(100));
  archive_discussion(archived, DiscussionTimestamp(150));

  ParsedDiscussionTurnPayload late_payload;
  late_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  late_payload.brief = "Late result";
  late_payload.points = {make_point("p1", 1U, "A", "B")};
  EXPECT_FALSE(apply_discussion_turn(archived,
                                     DiscussionTurnCommitInput{
                                         .attempt_id = a1.attempt_id,
                                         .provider = a1.provider,
                                         .role = a1.role,
                                         .payload = late_payload,
                                         .stderr_diagnostics = {},
                                         .tool_denial_detected = false,
                                         .dispatched_nudge_sequence = a1.max_nudge_sequence,
                                     },
                                     DiscussionTimestamp(200)));
  EXPECT_EQ(archived.state, AgentSessionState::ARCHIVED);
  EXPECT_TRUE(archived.turns.empty());

  EXPECT_FALSE(apply_discussion_turn_failure(archived,
                                             DiscussionTurnFailureInput{
                                                 .attempt_id = a1.attempt_id,
                                                 .message = "Late failure",
                                                 .stderr_diagnostics = "raw",
                                                 .blocking_tool_denial = false,
                                             },
                                             DiscussionTimestamp(250)));
  EXPECT_EQ(archived.state, AgentSessionState::ARCHIVED);

  // M7 case 2: Canceled attempt followed by retry has SAME provider/role/turn_number, DIFFERENT
  // attempt_id -> late completion from canceled attempt MUST be rejected!
  Discussion retried = make_test_discussion();
  DiscussionDispatchPlan const first = require_dispatch(retried);
  mark_turn_dispatched(retried, first, DiscussionTimestamp(100));
  cancel_active_discussion_turn(retried, DiscussionTimestamp(150));
  resume_discussion(retried, DiscussionTimestamp(200));
  DiscussionDispatchPlan const second = require_dispatch(retried);
  EXPECT_EQ(second.provider, first.provider);
  EXPECT_EQ(second.role, first.role);
  EXPECT_EQ(second.turn_number, first.turn_number);
  EXPECT_NE(second.attempt_id, first.attempt_id);
  mark_turn_dispatched(retried, second, DiscussionTimestamp(250));

  EXPECT_FALSE(apply_discussion_turn(retried,
                                     DiscussionTurnCommitInput{
                                         .attempt_id = first.attempt_id,
                                         .provider = first.provider,
                                         .role = first.role,
                                         .payload = late_payload,
                                         .stderr_diagnostics = {},
                                         .tool_denial_detected = false,
                                         .dispatched_nudge_sequence = first.max_nudge_sequence,
                                     },
                                     DiscussionTimestamp(300)));
  EXPECT_TRUE(retried.turns.empty());
  ASSERT_EQ(retried.active_turns.size(), 1U);
  EXPECT_EQ(retried.active_turns[0].attempt_id, second.attempt_id);

  // P8: Relative workspace_path is rejected on creation.
  EXPECT_THROW(static_cast<void>(create_discussion(
                   DiscussionCreateRequest{
                       .id = DiscussionId("disc-rel"),
                       .topic = "Relative path test",
                       .location =
                           DiscussionLocation{
                               .tray_key = "anonymous:1",
                               .tray_label = "rel",
                               .workspace_path = "relative/dir",
                               .is_git_repository = false,
                           },
                   },
                   DiscussionTimestamp(100))),
               std::invalid_argument);
}

TEST(DiscussionReducerTest,
     RejectsInvalidReviewerStancesEmptyArrayRewritesAndCollidingNewPointIds) {
  auto build_three_turn_state = []() {
    Discussion discussion = make_test_discussion();
    DiscussionDispatchPlan const p1 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
    ParsedDiscussionTurnPayload t1;
    t1.verdict = DiscussionTurnVerdict::PROPOSAL;
    t1.brief = "Stable brief";
    t1.has_working_assumptions = true;
    t1.working_assumptions = {"No external DB"};
    t1.has_points = true;
    t1.points = {
        make_point("p1", 1U, "Storage", "Protobuf"),
        make_point("p2", 1U, "Timeout", "30s"),
    };
    t1.point_stances = {
        make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Simple"),
        make_stance("p2", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Short"),
    };
    commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(150));

    DiscussionDispatchPlan const p2 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p2, DiscussionTimestamp(200));
    ParsedDiscussionTurnPayload t2;
    t2.verdict = DiscussionTurnVerdict::PUSHBACK;
    t2.disputed_decision = "p2";
    t2.evidence = "runner.cc:1";
    t2.resolution_condition = "Raise timeout to 180s";
    t2.point_stances = {
        make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
        make_stance("p2", 1U, p2.provider, DiscussionPointStanceKind::DISSENT, "Too short", "180s"),
    };
    commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(250));

    DiscussionDispatchPlan const p3 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p3, DiscussionTimestamp(300));
    ParsedDiscussionTurnPayload t3;
    t3.verdict = DiscussionTurnVerdict::PROPOSAL;
    t3.brief = "Stable brief";
    t3.has_points = true;
    t3.points = {
        make_point("p1", 1U, "Storage", "Protobuf"),
        make_point("p2", 2U, "Timeout", "180s"),
    };
    t3.point_stances = {
        make_stance("p1", 1U, p3.provider, DiscussionPointStanceKind::SUPPORT, "Simple"),
        make_stance("p2", 2U, p3.provider, DiscussionPointStanceKind::SUPPORT, "Updated"),
    };
    commit_turn(discussion, p3, std::move(t3), DiscussionTimestamp(350));
    return discussion;
  };

  // R1a: Reviewer returns AGREED with dissent on wrong revision (p1 rev 2 when p1 is rev 1) ->
  // dispatch validator rejects it AND even direct commit NEVER produces Verified!
  {
    Discussion discussion = build_three_turn_state();
    DiscussionDispatchPlan const p4 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p4, DiscussionTimestamp(400));

    ParsedDiscussionTurnPayload bad_rev_dissent;
    bad_rev_dissent.verdict = DiscussionTurnVerdict::AGREED;
    bad_rev_dissent.point_stances = {
        make_stance("p1", 2U, p4.provider, DiscussionPointStanceKind::DISSENT, "Actually disagree"),
        make_stance("p2", 2U, p4.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
    };
    EXPECT_TRUE(
        validate_turn_payload_for_dispatch(discussion, p4.role, bad_rev_dissent).has_value());
    commit_turn(discussion, p4, std::move(bad_rev_dissent), DiscussionTimestamp(450));
    EXPECT_FALSE(is_brief_fully_verified(discussion));
    EXPECT_NE(discussion.resolution_status, DiscussionResolutionStatus::VERIFIED);
    std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
    ASSERT_EQ(summaries.size(), 2U);
    EXPECT_EQ(summaries[0].point.id, DecisionPointId("p1"));
    EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::PENDING);
  }

  // R1b: Reviewer explicit empty arrays ("points": [], "working_assumptions": []) when canonical
  // proposal is non-empty -> rejected by validator AND direct commit cannot verify!
  {
    Discussion discussion = build_three_turn_state();
    DiscussionDispatchPlan const p4 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p4, DiscussionTimestamp(400));

    ParsedDiscussionTurnPayload empty_override;
    empty_override.verdict = DiscussionTurnVerdict::AGREED;
    empty_override.has_points = true;
    empty_override.points = {};
    empty_override.has_working_assumptions = true;
    empty_override.working_assumptions = {};
    empty_override.point_stances = {
        make_stance("p2", 2U, p4.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
    };
    EXPECT_TRUE(
        validate_turn_payload_for_dispatch(discussion, p4.role, empty_override).has_value());
    commit_turn(discussion, p4, std::move(empty_override), DiscussionTimestamp(450));
    EXPECT_FALSE(is_brief_fully_verified(discussion));
    EXPECT_EQ(discussion.current_points.size(), 2U);
    EXPECT_EQ(discussion.working_assumptions.size(), 1U);
  }

  // R5: Reviewer new_points colliding with existing p1 -> rejected by validator AND direct commit
  // cannot falsely verify!
  {
    Discussion discussion = build_three_turn_state();
    DiscussionDispatchPlan const p4 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p4, DiscussionTimestamp(400));

    ParsedDiscussionTurnPayload colliding_new_point;
    colliding_new_point.verdict = DiscussionTurnVerdict::AGREED;
    colliding_new_point.point_stances = {
        make_stance("p1", 1U, p4.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
        make_stance("p2", 2U, p4.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
    };
    colliding_new_point.new_points = {
        make_point("p1", 1U, "Colliding new decision", "Should not vanish"),
    };
    EXPECT_TRUE(
        validate_turn_payload_for_dispatch(discussion, p4.role, colliding_new_point).has_value());
    commit_turn(discussion, p4, std::move(colliding_new_point), DiscussionTimestamp(450));
    EXPECT_FALSE(is_brief_fully_verified(discussion));
  }

  // Positive control: Reviewer omitting unaffected p1 and supporting revised p2 rev 2 DOES verify!
  {
    Discussion discussion = build_three_turn_state();
    DiscussionDispatchPlan const p4 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p4, DiscussionTimestamp(400));

    ParsedDiscussionTurnPayload valid_partial;
    valid_partial.verdict = DiscussionTurnVerdict::AGREED;
    valid_partial.point_stances = {
        make_stance("p2", 2U, p4.provider, DiscussionPointStanceKind::SUPPORT, "OK"),
    };
    EXPECT_FALSE(
        validate_turn_payload_for_dispatch(discussion, p4.role, valid_partial).has_value());
    commit_turn(discussion, p4, std::move(valid_partial), DiscussionTimestamp(450));
    EXPECT_TRUE(is_brief_fully_verified(discussion));
    EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::VERIFIED);
  }
}

TEST(DiscussionReducerTest,
     OperationalHardBlocksPreserveTurnSlotOnTurnOneAndTurnSixAndRejectBareHardBlock) {
  // R2 Reproduction A: Turn 1 operational hard block preserves Proposer Turn 1 and does not mark
  // nudges addressed.
  Discussion d1 = make_test_discussion();
  append_discussion_nudge(d1, "Keep it tiny", DiscussionTimestamp(1050));
  DiscussionDispatchPlan const p1 = require_dispatch(d1);
  mark_turn_dispatched(d1, p1, DiscussionTimestamp(1100));

  ParsedDiscussionTurnPayload op_block;
  op_block.verdict = DiscussionTurnVerdict::PUSHBACK;
  op_block.hard_blocked = true;
  op_block.hard_block_kind = DiscussionHardBlockKind::OPERATIONAL;
  op_block.hard_block_reason = "Authentication required";
  EXPECT_FALSE(validate_turn_payload_for_dispatch(d1, p1.role, op_block).has_value());
  commit_turn(d1, p1, op_block, DiscussionTimestamp(1200));

  EXPECT_EQ(d1.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(d1.resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
  EXPECT_EQ(d1.needs_action_reason, DiscussionNeedsActionReason::OPERATIONAL_FAILURE);
  EXPECT_TRUE(d1.turns.empty());
  EXPECT_EQ(d1.burst_turns_completed, 0U);
  ASSERT_EQ(d1.nudges.size(), 1U);
  EXPECT_FALSE(d1.nudges[0].addressed);

  // R9: Resume on unpaused operational failure MUST be a no-op!
  EXPECT_FALSE(d1.paused);
  resume_discussion(d1, DiscussionTimestamp(1250));
  EXPECT_EQ(d1.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_FALSE(next_discussion_dispatch(d1).has_value());

  // Retry re-dispatches Proposer Turn 1 with a fresh attempt_id.
  EXPECT_TRUE(retry_discussion_turn(d1, DiscussionTimestamp(1300)));
  DiscussionDispatchPlan const p1_retry = require_dispatch(d1);
  EXPECT_EQ(p1_retry.provider, p1.provider);
  EXPECT_EQ(p1_retry.role, DiscussionTurnRole::PROPOSER);
  EXPECT_EQ(p1_retry.turn_number, 1U);
  EXPECT_NE(p1_retry.attempt_id, p1.attempt_id);

  // R2 Reproduction B: Turn 6 operational hard block does NOT exhaust burst ceiling -> Retry
  // dispatches Turn 6 cleanly without stalling!
  Discussion d6 = make_test_discussion();
  d6.burst_turns_completed = 5U;
  DiscussionDispatchPlan const p6 = require_dispatch(d6);
  EXPECT_EQ(p6.role, DiscussionTurnRole::REVIEWER);
  mark_turn_dispatched(d6, p6, DiscussionTimestamp(2000));
  commit_turn(d6, p6, op_block, DiscussionTimestamp(2100));

  EXPECT_EQ(d6.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(d6.burst_turns_completed, 5U);
  EXPECT_TRUE(retry_discussion_turn(d6, DiscussionTimestamp(2200)));
  EXPECT_EQ(d6.state, AgentSessionState::WORKING);
  DiscussionDispatchPlan const p6_retry = require_dispatch(d6);
  EXPECT_EQ(p6_retry.role, DiscussionTurnRole::REVIEWER);
  EXPECT_NE(p6_retry.attempt_id, p6.attempt_id);

  // R2: Bare hard_blocked=true (user_decision with zero questions) rejected by validator, and
  // direct commit fails safely as retryable operational failure rather than 0-question block.
  Discussion d_bare = make_test_discussion();
  DiscussionDispatchPlan const pb = require_dispatch(d_bare);
  mark_turn_dispatched(d_bare, pb, DiscussionTimestamp(3000));
  ParsedDiscussionTurnPayload bare_block;
  bare_block.verdict = DiscussionTurnVerdict::PUSHBACK;
  bare_block.hard_blocked = true;
  EXPECT_TRUE(validate_turn_payload_for_dispatch(d_bare, pb.role, bare_block).has_value());
  commit_turn(d_bare, pb, std::move(bare_block), DiscussionTimestamp(3100));
  EXPECT_EQ(d_bare.resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
  EXPECT_TRUE(d_bare.turns.empty());
}

TEST(DiscussionReducerTest,
     InFlightEchoDoesNotReopenAnsweredDecisionAndPromptReplaysAnsweredQuestionContext) {
  Discussion discussion = make_test_discussion();

  // Turn 1 raises u1 with options + recommendation.
  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Support external folders";
  t1.points = {make_point("p1", 1U, "Scope", "Any directory")};
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Flexible"),
  };
  t1.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Allow non-git folders?",
          .options = {"A: Yes", "B: No"},
          .recommendation = "A: Yes",
      },
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  // Turn 2 (Reviewer) starts with u1 in prompt (dispatched_nudge_sequence == 0).
  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  EXPECT_EQ(p2.max_nudge_sequence, 0U);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));

  // While Turn 2 is running, user answers u1 -> parent closes u1.
  append_discussion_nudge(discussion, "A", DiscussionTimestamp(350), {"u1"});
  EXPECT_TRUE(discussion.batched_user_decisions.empty());

  // Turn 2 finishes echoing u1 with the SAME question AND also raises a genuinely different
  // question reusing id u1 -> stale u1 echo is ignored, genuinely new question gets u2!
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "Agreed"),
  };
  t2.deferred_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Allow non-git folders?",
          .options = {"A: Yes", "B: No"},
          .recommendation = "A: Yes",
      },
      DiscussionUserDecision{
          .id = "u1",
          .question = "Also allow symlinks?",
          .options = {"No", "Yes"},
          .recommendation = "No",
      },
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));

  // Stale answered u1 was NOT reopened; only the brand-new question exists under u2!
  ASSERT_EQ(discussion.batched_user_decisions.size(), 1U);
  EXPECT_EQ(discussion.batched_user_decisions[0].id, "u2");
  EXPECT_EQ(discussion.batched_user_decisions[0].question, "Also allow symlinks?");

  // R3b: Prompt replays original question, options, and recommendation alongside user's "A" answer!
  std::string const next_prompt = build_discussion_turn_prompt(
      discussion, AgentProvider::ANTIGRAVITY, DiscussionTurnRole::PROPOSER, 3U);
  EXPECT_NE(next_prompt.find("[answers: u1] A"), std::string::npos);
  EXPECT_NE(next_prompt.find("Answered [u1] Allow non-git folders?"), std::string::npos);
  EXPECT_NE(next_prompt.find("A: Yes | B: No"), std::string::npos);
  EXPECT_NE(next_prompt.find("[recommended: A: Yes]"), std::string::npos);
}

TEST(DiscussionReducerTest,
     PausedVerifiedNudgeUpdatesStatusDetailAndDowngradesPointConsensusWhilePreservingStances) {
  Discussion discussion = make_test_discussion();

  DiscussionDispatchPlan const p1 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
  ParsedDiscussionTurnPayload t1;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.brief = "Use protobuf";
  t1.points = {make_point("p1", 1U, "Format", "Protobuf")};
  t1.point_stances = {
      make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Compact"),
  };
  commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(200));

  DiscussionDispatchPlan const p2 = require_dispatch(discussion);
  mark_turn_dispatched(discussion, p2, DiscussionTimestamp(300));
  ParsedDiscussionTurnPayload t2;
  t2.verdict = DiscussionTurnVerdict::AGREED;
  t2.point_stances = {
      make_stance("p1", 1U, p2.provider, DiscussionPointStanceKind::SUPPORT, "Matches repo"),
  };
  commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(400));
  ASSERT_TRUE(is_brief_fully_verified(discussion));
  ASSERT_EQ(discussion.status_detail, "Verified");

  // R4: Pause Verified discussion and submit a user nudge -> status_detail and point consensus must
  // immediately reflect pending re-verification while preserving historical stances!
  pause_discussion(discussion);
  append_discussion_nudge(discussion, "Also require schema version bump", DiscussionTimestamp(500));

  EXPECT_FALSE(is_brief_fully_verified(discussion));
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::UNVERIFIED_PENDING);
  EXPECT_EQ(discussion.status_detail, "Pending re-review after user nudge");

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 1U);
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::PENDING);
  EXPECT_EQ(summaries[0].stances.size(), 2U);
}

TEST(DiscussionReducerTest,
     InFlightAnswerToLastDecisionAndNudgeDuringOperationalRecoveryPreserveContracts) {
  // F1 (unpaused): Proposer raises u1; Reviewer dispatches with u1 open and returns a valid
  // user_decision hard_block without repeating u1 while user answers u1 in flight -> MUST start
  // follow-up Burst 2 instead of misclassifying as an operational failure!
  {
    Discussion discussion = make_test_discussion();
    DiscussionDispatchPlan const p1 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
    ParsedDiscussionTurnPayload t1;
    t1.verdict = DiscussionTurnVerdict::PROPOSAL;
    t1.brief = "Wait on scope";
    t1.points = {make_point("p1", 1U, "Scope", "Minimal")};
    t1.point_stances = {
        make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Small"),
    };
    t1.deferred_user_decisions = {
        DiscussionUserDecision{
            .id = "u1", .question = "Ship CLI?", .options = {"Yes", "No"}, .recommendation = "Yes"},
    };
    commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(150));

    DiscussionDispatchPlan const p2 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p2, DiscussionTimestamp(200));
    ParsedDiscussionTurnPayload t2;
    t2.verdict = DiscussionTurnVerdict::PUSHBACK;
    t2.hard_blocked = true;
    t2.hard_block_kind = DiscussionHardBlockKind::USER_DECISION;
    // Valid against the dispatch snapshot where u1 is open.
    EXPECT_FALSE(validate_turn_payload_for_dispatch(discussion, p2.role, t2).has_value());

    // User answers u1 while Reviewer is running.
    append_discussion_nudge(discussion, "Yes, ship CLI.", DiscussionTimestamp(250), {"u1"});
    EXPECT_TRUE(discussion.batched_user_decisions.empty());

    commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(300));
    EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
    EXPECT_EQ(discussion.burst_number, 2U);
    EXPECT_FALSE(discussion.needs_action_reason.has_value());
    DiscussionDispatchPlan const p3 = require_dispatch(discussion);
    EXPECT_EQ(p3.role, DiscussionTurnRole::PROPOSER);
    EXPECT_EQ(p3.max_nudge_sequence, 1U);
  }

  // F1 (paused): Same sequence while paused -> lands in UNREAD_FINISHED pending re-review, and
  // Resume cleanly starts Burst 2 instead of getting stuck in operational recovery!
  {
    Discussion discussion = make_test_discussion();
    DiscussionDispatchPlan const p1 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
    ParsedDiscussionTurnPayload t1;
    t1.verdict = DiscussionTurnVerdict::PROPOSAL;
    t1.brief = "Wait on scope";
    t1.points = {make_point("p1", 1U, "Scope", "Minimal")};
    t1.point_stances = {
        make_stance("p1", 1U, p1.provider, DiscussionPointStanceKind::SUPPORT, "Small"),
    };
    t1.deferred_user_decisions = {
        DiscussionUserDecision{
            .id = "u1", .question = "Ship CLI?", .options = {"Yes", "No"}, .recommendation = "Yes"},
    };
    commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(150));

    DiscussionDispatchPlan const p2 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p2, DiscussionTimestamp(200));
    pause_discussion(discussion);
    append_discussion_nudge(discussion, "Yes, ship CLI.", DiscussionTimestamp(250), {"u1"});

    ParsedDiscussionTurnPayload t2;
    t2.verdict = DiscussionTurnVerdict::PUSHBACK;
    t2.hard_blocked = true;
    t2.hard_block_kind = DiscussionHardBlockKind::USER_DECISION;
    commit_turn(discussion, p2, std::move(t2), DiscussionTimestamp(300));

    EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
    EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::UNVERIFIED_PENDING);
    EXPECT_FALSE(discussion.needs_action_reason.has_value());
    resume_discussion(discussion, DiscussionTimestamp(350));
    EXPECT_EQ(discussion.state, AgentSessionState::WORKING);
    EXPECT_EQ(discussion.burst_number, 2U);
    EXPECT_TRUE(next_discussion_dispatch(discussion).has_value());
  }

  // F2: Submitting a nudge during INTERRUPTED or OPERATIONAL_FAILURE queues the nudge without
  // bypassing Retry or altering the interrupted turn's provider/role/burst!
  {
    Discussion discussion = make_test_discussion();
    DiscussionDispatchPlan const p1 = require_dispatch(discussion);
    mark_turn_dispatched(discussion, p1, DiscussionTimestamp(100));
    ParsedDiscussionTurnPayload t1;
    t1.verdict = DiscussionTurnVerdict::PROPOSAL;
    t1.brief = "v1";
    t1.points = {make_point("p1", 1U, "Core", "Simple")};
    commit_turn(discussion, p1, std::move(t1), DiscussionTimestamp(150));

    DiscussionDispatchPlan const p2 = require_dispatch(discussion);
    EXPECT_EQ(p2.role, DiscussionTurnRole::REVIEWER);
    mark_turn_dispatched(discussion, p2, DiscussionTimestamp(200));
    ASSERT_TRUE(reconcile_discussion_restart(discussion, DiscussionTimestamp(250)));

    append_discussion_nudge(discussion, "Also inspect timeout handling", DiscussionTimestamp(300));
    EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);
    EXPECT_EQ(discussion.needs_action_reason, DiscussionNeedsActionReason::INTERRUPTED);
    EXPECT_EQ(discussion.burst_number, 1U);
    ASSERT_EQ(discussion.nudges.size(), 1U);
    EXPECT_FALSE(discussion.nudges[0].addressed);

    EXPECT_TRUE(retry_discussion_turn(discussion, DiscussionTimestamp(350)));
    DiscussionDispatchPlan const p2_retry = require_dispatch(discussion);
    EXPECT_EQ(p2_retry.burst_number, 1U);
    EXPECT_EQ(p2_retry.turn_number, 2U);
    EXPECT_EQ(p2_retry.provider, p2.provider);
    EXPECT_EQ(p2_retry.role, DiscussionTurnRole::REVIEWER);
    EXPECT_EQ(p2_retry.max_nudge_sequence, 1U);
  }

  // Turn 1 prompt example trailer cites only turn 1 so it stays valid on Turn 1.
  Discussion fresh = make_test_discussion();
  std::string const t1_prompt = build_discussion_turn_prompt(fresh, AgentProvider::ANTIGRAVITY,
                                                             DiscussionTurnRole::PROPOSER, 1U);
  EXPECT_NE(t1_prompt.find(R"("source_turns":[1])"), std::string::npos);
  EXPECT_EQ(t1_prompt.find(R"("source_turns":[1,2])"), std::string::npos);
}

TEST(DiscussionReducerTest, ReopenArchivedDiscussionReturnsToSeenIdleWithoutAutoDispatch) {
  Discussion discussion = make_test_discussion();
  archive_discussion(discussion, DiscussionTimestamp(500));
  ASSERT_EQ(discussion.state, AgentSessionState::ARCHIVED);
  EXPECT_TRUE(reopen_archived_discussion(discussion, DiscussionTimestamp(600)));
  EXPECT_EQ(discussion.state, AgentSessionState::SEEN_IDLE);
  EXPECT_FALSE(discussion.burst_in_progress);
  EXPECT_FALSE(next_discussion_dispatch(discussion).has_value());
  EXPECT_FALSE(reopen_archived_discussion(discussion, DiscussionTimestamp(700)));
}

TEST(DiscussionReducerTest, SynthesisModeDefaultsValidationHappyPathAndFollowUpBurst) {
  DiscussionLocation const loc{
      .tray_key = "worktree:/tmp/demo",
      .tray_label = "demo",
      .workspace_path = "/tmp/demo",
      .is_git_repository = true,
  };

  // Default creation produces SYNTHESIS mode with Agy manager and Agy + Codex contributors.
  Discussion synth = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-synth-default"),
          .topic = "Design cache invalidation",
          .location = loc,
      },
      DiscussionTimestamp(1000));
  EXPECT_EQ(synth.mode, DiscussionMode::SYNTHESIS);
  EXPECT_EQ(synth.manager_provider, std::optional<AgentProvider>(AgentProvider::ANTIGRAVITY));
  EXPECT_EQ(synth.participants,
            (std::vector<AgentProvider>{AgentProvider::ANTIGRAVITY, AgentProvider::CODEX}));
  EXPECT_FALSE(is_brief_fully_verified(synth));
  EXPECT_FALSE(is_brief_synthesized(synth));

  // Alternative manager Codex with [Agy, Codex] and with [Agy, Claude] are both valid.
  Discussion codex_mgr = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-synth-codex"),
          .topic = "Codex as synthesis manager",
          .location = loc,
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CLAUDE_CODE},
          .mode = DiscussionMode::SYNTHESIS,
          .manager_provider = AgentProvider::CODEX,
      },
      DiscussionTimestamp(1000));
  EXPECT_EQ(codex_mgr.manager_provider, std::optional<AgentProvider>(AgentProvider::CODEX));
  EXPECT_EQ(discussion_eligible_providers(codex_mgr),
            (std::vector<AgentProvider>{AgentProvider::CODEX, AgentProvider::ANTIGRAVITY,
                                        AgentProvider::CLAUDE_CODE}));

  // Invalid configurations rejected upfront.
  EXPECT_THROW(static_cast<void>(create_discussion(
                   DiscussionCreateRequest{
                       .id = DiscussionId("bad-only-mgr"),
                       .topic = "Invalid single same contributor",
                       .location = loc,
                       .participants = {AgentProvider::ANTIGRAVITY},
                       .mode = DiscussionMode::SYNTHESIS,
                       .manager_provider = AgentProvider::ANTIGRAVITY,
                   },
                   DiscussionTimestamp(1000))),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(create_discussion(
                   DiscussionCreateRequest{
                       .id = DiscussionId("bad-dup"),
                       .topic = "Duplicate contributors",
                       .location = loc,
                       .participants = {AgentProvider::CODEX, AgentProvider::CODEX},
                       .mode = DiscussionMode::SYNTHESIS,
                       .manager_provider = AgentProvider::ANTIGRAVITY,
                   },
                   DiscussionTimestamp(1000))),
               std::invalid_argument);
  EXPECT_THROW(static_cast<void>(create_discussion(
                   DiscussionCreateRequest{
                       .id = DiscussionId("bad-iter-mgr"),
                       .topic = "Iterative with manager",
                       .location = loc,
                       .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                       .mode = DiscussionMode::ITERATIVE,
                       .manager_provider = AgentProvider::ANTIGRAVITY,
                   },
                   DiscussionTimestamp(1000))),
               std::invalid_argument);

  // Burst 1 fans out 2 parallel CONTRIBUTOR plans with unique monotonic attempt IDs.
  std::vector<DiscussionDispatchPlan> const fanout = next_discussion_dispatches(synth);
  ASSERT_EQ(fanout.size(), 2U);
  EXPECT_EQ(fanout[0].provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(fanout[0].role, DiscussionTurnRole::CONTRIBUTOR);
  EXPECT_EQ(fanout[0].attempt_id, 1U);
  EXPECT_EQ(fanout[1].provider, AgentProvider::CODEX);
  EXPECT_EQ(fanout[1].role, DiscussionTurnRole::CONTRIBUTOR);
  EXPECT_EQ(fanout[1].attempt_id, 2U);

  mark_turns_dispatched(synth, fanout, DiscussionTimestamp(1100));
  EXPECT_EQ(synth.active_turns.size(), 2U);
  // While active_turns is non-empty, next_discussion_dispatches MUST return empty.
  EXPECT_TRUE(next_discussion_dispatches(synth).empty());

  // Commit contributors in reverse order (Codex first, then Agy); plain prose requires no trailer.
  ParsedDiscussionTurnPayload codex_draft;
  codex_draft.verdict = DiscussionTurnVerdict::PROPOSAL;
  codex_draft.prose = "Codex independent draft: use versioned keys.";
  ASSERT_TRUE(apply_discussion_turn(synth,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = fanout[1].attempt_id,
                                        .provider = fanout[1].provider,
                                        .role = fanout[1].role,
                                        .payload = std::move(codex_draft),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(1150)));
  EXPECT_EQ(synth.active_turns.size(), 1U);
  EXPECT_TRUE(next_discussion_dispatches(synth).empty());

  // Stale attempt ID rejected cleanly.
  ParsedDiscussionTurnPayload stale_draft;
  stale_draft.verdict = DiscussionTurnVerdict::PROPOSAL;
  stale_draft.prose = "Stale duplicate";
  EXPECT_FALSE(apply_discussion_turn(synth,
                                     DiscussionTurnCommitInput{
                                         .attempt_id = fanout[1].attempt_id,
                                         .provider = fanout[1].provider,
                                         .role = fanout[1].role,
                                         .payload = std::move(stale_draft),
                                         .stderr_diagnostics = {},
                                         .tool_denial_detected = false,
                                         .dispatched_nudge_sequence = 0U,
                                     },
                                     DiscussionTimestamp(1160)));

  ParsedDiscussionTurnPayload agy_draft;
  agy_draft.verdict = DiscussionTurnVerdict::PROPOSAL;
  agy_draft.prose = "Agy independent draft: add TTL fallback.";
  ASSERT_TRUE(apply_discussion_turn(synth,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = fanout[0].attempt_id,
                                        .provider = fanout[0].provider,
                                        .role = fanout[0].role,
                                        .payload = std::move(agy_draft),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(1200)));
  EXPECT_TRUE(synth.active_turns.empty());
  EXPECT_EQ(synth.turns.size(), 2U);

  // Now Burst 1 dispatches exactly one manager SYNTHESIZER turn.
  std::vector<DiscussionDispatchPlan> const synth_plans = next_discussion_dispatches(synth);
  ASSERT_EQ(synth_plans.size(), 1U);
  EXPECT_EQ(synth_plans[0].provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(synth_plans[0].role, DiscussionTurnRole::SYNTHESIZER);
  EXPECT_EQ(synth_plans[0].burst_number, 1U);
  EXPECT_EQ(synth_plans[0].attempt_id, 3U);
  mark_turns_dispatched(synth, synth_plans, DiscussionTimestamp(1250));

  ParsedDiscussionTurnPayload synth_payload;
  synth_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  synth_payload.prose = "Combined versioned keys with TTL fallback.";
  synth_payload.brief = "Use versioned cache keys with bounded TTL fallback.";
  synth_payload.points = {make_point("p1", 1U, "Invalidation", "Versioned keys + TTL")};
  synth_payload.point_stances = {make_stance("p1", 1U, AgentProvider::ANTIGRAVITY,
                                             DiscussionPointStanceKind::SUPPORT,
                                             "Covers both drafts cleanly")};
  ASSERT_TRUE(apply_discussion_turn(synth,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = synth_plans[0].attempt_id,
                                        .provider = synth_plans[0].provider,
                                        .role = synth_plans[0].role,
                                        .payload = std::move(synth_payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(1300)));
  EXPECT_EQ(synth.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(synth.resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
  EXPECT_FALSE(synth.burst_in_progress);
  EXPECT_TRUE(is_brief_synthesized(synth));
  EXPECT_FALSE(is_brief_fully_verified(synth));
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(synth);
  ASSERT_EQ(summaries.size(), 1U);
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::SYNTHESIZED);
  EXPECT_TRUE(summaries[0].pending_providers.empty());

  // Archive and reopen of a settled SYNTHESIZED discussion preserves SYNTHESIZED status.
  archive_discussion(synth, DiscussionTimestamp(1400));
  EXPECT_TRUE(synth.settled_before_archive);
  ASSERT_TRUE(reopen_archived_discussion(synth, DiscussionTimestamp(1450)));
  EXPECT_EQ(synth.resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
  EXPECT_EQ(synth.state, AgentSessionState::SEEN_IDLE);

  // Burst 2+: follow-up user nudge increments burst_number and dispatches ONLY manager SYNTHESIZER.
  append_discussion_nudge(synth, "Keep TTL under 60s.", DiscussionTimestamp(1500));
  EXPECT_EQ(synth.burst_number, 2U);
  EXPECT_TRUE(synth.burst_in_progress);
  EXPECT_EQ(synth.state, AgentSessionState::WORKING);
  EXPECT_EQ(synth.resolution_status, DiscussionResolutionStatus::IN_PROGRESS);
  EXPECT_FALSE(is_brief_synthesized(synth));

  std::vector<DiscussionDispatchPlan> const b2_plans = next_discussion_dispatches(synth);
  ASSERT_EQ(b2_plans.size(), 1U);
  EXPECT_EQ(b2_plans[0].provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(b2_plans[0].role, DiscussionTurnRole::SYNTHESIZER);
  EXPECT_EQ(b2_plans[0].burst_number, 2U);
  EXPECT_EQ(b2_plans[0].max_nudge_sequence, 1U);
  mark_turns_dispatched(synth, b2_plans, DiscussionTimestamp(1550));

  ParsedDiscussionTurnPayload b2_payload;
  b2_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  b2_payload.prose = "Updated TTL to 60s.";
  b2_payload.brief = "Use versioned cache keys with 60s TTL fallback.";
  b2_payload.points = {make_point("p1", 2U, "Invalidation", "Versioned keys + 60s TTL")};
  b2_payload.point_stances = {make_stance("p1", 2U, AgentProvider::ANTIGRAVITY,
                                          DiscussionPointStanceKind::SUPPORT,
                                          "Incorporates 60s user requirement")};
  ASSERT_TRUE(apply_discussion_turn(synth,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = b2_plans[0].attempt_id,
                                        .provider = b2_plans[0].provider,
                                        .role = b2_plans[0].role,
                                        .payload = std::move(b2_payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = b2_plans[0].max_nudge_sequence,
                                    },
                                    DiscussionTimestamp(1600)));
  EXPECT_EQ(synth.resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
  EXPECT_TRUE(is_brief_synthesized(synth));
  EXPECT_TRUE(synth.nudges[0].addressed);
}

TEST(DiscussionReducerTest, SynthesisUnfinishedBurst1ArchiveReopenNudgeAndCancelRecovery) {
  DiscussionLocation const loc{
      .tray_key = "worktree:/tmp/demo",
      .tray_label = "demo",
      .workspace_path = "/tmp/demo",
      .is_git_repository = true,
  };

  // Scenario A (p5 regression): archive after 1 contributor commits -> reopen -> user nudge ->
  // runs ONLY the missing contributor without rerunning committed one -> Burst-1 synthesizer
  // receives both drafts + accumulated nudge -> settles cleanly to SYNTHESIZED!
  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-p5-archive"),
          .topic = "Unfinished Burst-1 archive/reopen/nudge",
          .location = loc,
      },
      DiscussionTimestamp(1000));
  std::vector<DiscussionDispatchPlan> const initial = next_discussion_dispatches(disc);
  ASSERT_EQ(initial.size(), 2U);
  mark_turns_dispatched(disc, initial, DiscussionTimestamp(1010));

  // Commit ONLY Agy contributor draft; Codex is still in flight.
  ParsedDiscussionTurnPayload agy_draft;
  agy_draft.verdict = DiscussionTurnVerdict::PROPOSAL;
  agy_draft.prose = "Agy initial draft committed before archive.";
  ASSERT_TRUE(apply_discussion_turn(disc,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = initial[0].attempt_id,
                                        .provider = initial[0].provider,
                                        .role = initial[0].role,
                                        .payload = std::move(agy_draft),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(1020)));
  ASSERT_EQ(disc.turns.size(), 1U);

  archive_discussion(disc, DiscussionTimestamp(1100));
  EXPECT_FALSE(disc.settled_before_archive);
  EXPECT_TRUE(disc.active_turns.empty());

  ASSERT_TRUE(reopen_archived_discussion(disc, DiscussionTimestamp(1200)));
  EXPECT_EQ(disc.state, AgentSessionState::SEEN_IDLE);
  EXPECT_EQ(disc.resolution_status, DiscussionResolutionStatus::UNVERIFIED_PENDING);
  EXPECT_EQ(disc.burst_number, 1U);

  // User sends a steering nudge while Burst 1 is still unfinished.
  append_discussion_nudge(disc, "Prioritize low latency.", DiscussionTimestamp(1300));
  EXPECT_EQ(disc.burst_number, 1U);
  EXPECT_TRUE(disc.burst_in_progress);
  EXPECT_EQ(disc.state, AgentSessionState::WORKING);
  EXPECT_EQ(disc.resolution_status, DiscussionResolutionStatus::IN_PROGRESS);
  ASSERT_EQ(disc.nudges.size(), 1U);
  EXPECT_FALSE(disc.nudges[0].addressed);

  // Dispatch MUST run ONLY missing contributor Codex (NEVER rerun committed Agy!).
  std::vector<DiscussionDispatchPlan> const missing = next_discussion_dispatches(disc);
  ASSERT_EQ(missing.size(), 1U);
  EXPECT_EQ(missing[0].provider, AgentProvider::CODEX);
  EXPECT_EQ(missing[0].role, DiscussionTurnRole::CONTRIBUTOR);
  EXPECT_EQ(missing[0].burst_number, 1U);
  EXPECT_EQ(missing[0].max_nudge_sequence, 0U);

  // Independent contributor prompt MUST NOT contain the user nudge or sibling draft.
  std::string const codex_prompt = build_discussion_turn_prompt(
      disc, missing[0].provider, missing[0].role, missing[0].turn_number);
  EXPECT_EQ(codex_prompt.find("Prioritize low latency."), std::string::npos);
  EXPECT_EQ(codex_prompt.find("Agy initial draft committed before archive."), std::string::npos);

  mark_turns_dispatched(disc, missing, DiscussionTimestamp(1310));
  ParsedDiscussionTurnPayload codex_draft;
  codex_draft.verdict = DiscussionTurnVerdict::PROPOSAL;
  codex_draft.prose = "Codex initial draft after reopen.";
  ASSERT_TRUE(apply_discussion_turn(disc,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = missing[0].attempt_id,
                                        .provider = missing[0].provider,
                                        .role = missing[0].role,
                                        .payload = std::move(codex_draft),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = missing[0].max_nudge_sequence,
                                    },
                                    DiscussionTimestamp(1320)));
  // Contributor commit MUST NEVER mark user nudges addressed!
  EXPECT_FALSE(disc.nudges[0].addressed);
  EXPECT_EQ(disc.turns.size(), 2U);

  // Next dispatch is the Burst-1 manager SYNTHESIZER with both drafts + accumulated nudge!
  std::vector<DiscussionDispatchPlan> const synth_plans = next_discussion_dispatches(disc);
  ASSERT_EQ(synth_plans.size(), 1U);
  EXPECT_EQ(synth_plans[0].provider, AgentProvider::ANTIGRAVITY);
  EXPECT_EQ(synth_plans[0].role, DiscussionTurnRole::SYNTHESIZER);
  EXPECT_EQ(synth_plans[0].burst_number, 1U);
  EXPECT_EQ(synth_plans[0].max_nudge_sequence, 1U);

  std::string const synth_prompt = build_discussion_turn_prompt(
      disc, synth_plans[0].provider, synth_plans[0].role, synth_plans[0].turn_number);
  EXPECT_NE(synth_prompt.find("Agy initial draft committed before archive."), std::string::npos);
  EXPECT_NE(synth_prompt.find("Codex initial draft after reopen."), std::string::npos);
  EXPECT_NE(synth_prompt.find("Prioritize low latency."), std::string::npos);

  mark_turns_dispatched(disc, synth_plans, DiscussionTimestamp(1330));
  ParsedDiscussionTurnPayload synth_payload;
  synth_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  synth_payload.prose = "Synthesized both drafts with low-latency focus.";
  synth_payload.brief = "Low-latency synthesized design.";
  synth_payload.points = {make_point("p1", 1U, "Latency", "Keep hot path lock-free")};
  synth_payload.point_stances = {make_stance("p1", 1U, AgentProvider::ANTIGRAVITY,
                                             DiscussionPointStanceKind::SUPPORT,
                                             "Addresses user steering and both drafts")};
  ASSERT_TRUE(
      apply_discussion_turn(disc,
                            DiscussionTurnCommitInput{
                                .attempt_id = synth_plans[0].attempt_id,
                                .provider = synth_plans[0].provider,
                                .role = synth_plans[0].role,
                                .payload = std::move(synth_payload),
                                .stderr_diagnostics = {},
                                .tool_denial_detected = false,
                                .dispatched_nudge_sequence = synth_plans[0].max_nudge_sequence,
                            },
                            DiscussionTimestamp(1350)));
  EXPECT_TRUE(disc.nudges[0].addressed);
  EXPECT_TRUE(is_brief_synthesized(disc));
  EXPECT_EQ(disc.resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
  EXPECT_EQ(disc.state, AgentSessionState::UNREAD_FINISHED);

  // Scenario B: cancel mid-Burst-1 -> nudge while paused -> resume keeps burst_number == 1 and
  // runs only missing contributor before synthesizer.
  Discussion cancelled = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-p5-cancel"),
          .topic = "Unfinished Burst-1 cancel/nudge/resume",
          .location = loc,
      },
      DiscussionTimestamp(2000));
  std::vector<DiscussionDispatchPlan> const c_init = next_discussion_dispatches(cancelled);
  ASSERT_EQ(c_init.size(), 2U);
  mark_turns_dispatched(cancelled, c_init, DiscussionTimestamp(2010));
  ParsedDiscussionTurnPayload c_agy;
  c_agy.verdict = DiscussionTurnVerdict::PROPOSAL;
  c_agy.prose = "Agy draft before cancel.";
  ASSERT_TRUE(apply_discussion_turn(cancelled,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = c_init[0].attempt_id,
                                        .provider = c_init[0].provider,
                                        .role = c_init[0].role,
                                        .payload = std::move(c_agy),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(2020)));
  cancel_active_discussion_turn(cancelled, DiscussionTimestamp(2030));
  EXPECT_TRUE(cancelled.paused);
  EXPECT_EQ(cancelled.resolution_status, DiscussionResolutionStatus::UNVERIFIED_PENDING);
  append_discussion_nudge(cancelled, "Keep memory bounded.", DiscussionTimestamp(2040));
  EXPECT_EQ(cancelled.burst_number, 1U);
  resume_discussion(cancelled, DiscussionTimestamp(2050));
  EXPECT_EQ(cancelled.burst_number, 1U);
  std::vector<DiscussionDispatchPlan> const c_next = next_discussion_dispatches(cancelled);
  ASSERT_EQ(c_next.size(), 1U);
  EXPECT_EQ(c_next[0].provider, AgentProvider::CODEX);
  EXPECT_EQ(c_next[0].role, DiscussionTurnRole::CONTRIBUTOR);
}

TEST(DiscussionReducerTest, AutopilotImplementerResolutionAndHandoffEligibility) {
  DiscussionLocation const loc{
      .tray_key = "worktree:/tmp/demo",
      .tray_label = "demo",
      .workspace_path = "/tmp/demo",
      .is_git_repository = true,
  };

  // Synthesis default implementer is manager_provider; explicit eligible override is respected;
  // ineligible override is rejected.
  Discussion synth = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-auto-synth"),
          .topic = "Autopilot synthesis eligibility",
          .location = loc,
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::SYNTHESIS,
          .manager_provider = AgentProvider::CODEX,
          .autopilot_enabled = true,
      },
      DiscussionTimestamp(1000));
  EXPECT_EQ(resolve_autopilot_implementer_provider(synth),
            std::optional<AgentProvider>(AgentProvider::CODEX));
  EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(synth));

  Discussion synth_override = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-auto-synth-ov"),
          .topic = "Autopilot synthesis override",
          .location = loc,
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::SYNTHESIS,
          .manager_provider = AgentProvider::CODEX,
          .autopilot_enabled = true,
          .autopilot_implementer_provider = AgentProvider::ANTIGRAVITY,
      },
      DiscussionTimestamp(1000));
  EXPECT_EQ(resolve_autopilot_implementer_provider(synth_override),
            std::optional<AgentProvider>(AgentProvider::ANTIGRAVITY));

  EXPECT_THROW(static_cast<void>(create_discussion(
                   DiscussionCreateRequest{
                       .id = DiscussionId("disc-auto-bad-impl"),
                       .topic = "Invalid autopilot implementer",
                       .location = loc,
                       .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                       .mode = DiscussionMode::SYNTHESIS,
                       .manager_provider = AgentProvider::CODEX,
                       .autopilot_enabled = true,
                       .autopilot_implementer_provider = AgentProvider::CLAUDE_CODE,
                   },
                   DiscussionTimestamp(1000))),
               std::invalid_argument);

  // Settle Synthesis discussion cleanly -> eligible for Autopilot handoff!
  std::vector<DiscussionDispatchPlan> const fanout = next_discussion_dispatches(synth);
  ASSERT_EQ(fanout.size(), 2U);
  mark_turns_dispatched(synth, fanout, DiscussionTimestamp(1010));
  for (std::size_t idx = 0U; idx < fanout.size(); ++idx) {
    ParsedDiscussionTurnPayload draft;
    draft.verdict = DiscussionTurnVerdict::PROPOSAL;
    draft.prose = "Contributor draft " + std::to_string(idx + 1U);
    ASSERT_TRUE(apply_discussion_turn(synth,
                                      DiscussionTurnCommitInput{
                                          .attempt_id = fanout[idx].attempt_id,
                                          .provider = fanout[idx].provider,
                                          .role = fanout[idx].role,
                                          .payload = std::move(draft),
                                          .stderr_diagnostics = {},
                                          .tool_denial_detected = false,
                                          .dispatched_nudge_sequence = 0U,
                                      },
                                      DiscussionTimestamp(1020 + static_cast<std::int64_t>(idx))));
  }
  std::vector<DiscussionDispatchPlan> const synth_plan = next_discussion_dispatches(synth);
  ASSERT_EQ(synth_plan.size(), 1U);
  mark_turns_dispatched(synth, synth_plan, DiscussionTimestamp(1030));
  ParsedDiscussionTurnPayload synth_payload;
  synth_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  synth_payload.prose = "Synthesized cleanly.";
  synth_payload.brief = "Implement clean design.";
  synth_payload.points = {make_point("p1", 1U, "Design", "Simple path")};
  synth_payload.point_stances = {
      make_stance("p1", 1U, AgentProvider::CODEX, DiscussionPointStanceKind::SUPPORT, "Clean")};
  ASSERT_TRUE(apply_discussion_turn(synth,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = synth_plan[0].attempt_id,
                                        .provider = synth_plan[0].provider,
                                        .role = synth_plan[0].role,
                                        .payload = std::move(synth_payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(1040)));
  EXPECT_TRUE(discussion_eligible_for_autopilot_handoff(synth));

  // Paused, disabled, already attempted, already bound, open user decisions, or any
  // controversial/pending point MUST block auto-handoff!
  {
    Discussion copy = synth;
    copy.autopilot_enabled = false;
    EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(copy));
  }
  {
    Discussion copy = synth;
    copy.paused = true;
    EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(copy));
  }
  {
    Discussion copy = synth;
    copy.autopilot_handoff_attempted_revision = copy.summary_revision;
    EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(copy));
  }
  {
    Discussion copy = synth;
    copy.bound_implementer_session_id = AgentSessionId("agent-1");
    EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(copy));
  }
  {
    Discussion copy = synth;
    copy.batched_user_decisions.push_back(DiscussionUserDecision{
        .id = "u1",
        .question = "Pick option?",
        .options = {"A", "B"},
        .recommendation = "A",
    });
    EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(copy));
  }
  {
    Discussion copy = synth;
    copy.current_points.push_back(DiscussionDecisionPoint{
        .id = DecisionPointId("p2"),
        .revision = 1U,
        .title = "Side point",
        .recommendation = "Pending outside point",
        .outside_signed_off_brief = true,
    });
    EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(copy));
  }

  // Iterative mode defaults to participants[0], respects explicit override, and requires VERIFIED.
  Discussion iter = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-auto-iter"),
          .topic = "Autopilot iterative eligibility",
          .location = loc,
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::ITERATIVE,
          .autopilot_enabled = true,
      },
      DiscussionTimestamp(2000));
  EXPECT_EQ(resolve_autopilot_implementer_provider(iter),
            std::optional<AgentProvider>(AgentProvider::ANTIGRAVITY));
  iter.autopilot_implementer_provider = AgentProvider::CODEX;
  EXPECT_EQ(resolve_autopilot_implementer_provider(iter),
            std::optional<AgentProvider>(AgentProvider::CODEX));

  std::optional<DiscussionDispatchPlan> const opt_p1 = next_discussion_dispatch(iter);
  if (!opt_p1.has_value()) {
    FAIL() << "expected initial iterative dispatch plan";
    return;
  }
  DiscussionDispatchPlan const p1 = *opt_p1;
  mark_turn_dispatched(iter, p1, DiscussionTimestamp(2010));
  ParsedDiscussionTurnPayload prop;
  prop.verdict = DiscussionTurnVerdict::PROPOSAL;
  prop.prose = "Proposal.";
  prop.brief = "Brief.";
  prop.points = {make_point("p1", 1U, "Design", "Simple")};
  prop.point_stances = {make_stance("p1", 1U, AgentProvider::ANTIGRAVITY,
                                    DiscussionPointStanceKind::SUPPORT, "Good")};
  ASSERT_TRUE(apply_discussion_turn(iter,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = p1.attempt_id,
                                        .provider = p1.provider,
                                        .role = p1.role,
                                        .payload = std::move(prop),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(2020)));
  EXPECT_FALSE(discussion_eligible_for_autopilot_handoff(iter));

  std::optional<DiscussionDispatchPlan> const opt_p2 = next_discussion_dispatch(iter);
  if (!opt_p2.has_value()) {
    FAIL() << "expected reviewer dispatch plan";
    return;
  }
  DiscussionDispatchPlan const p2 = *opt_p2;
  mark_turn_dispatched(iter, p2, DiscussionTimestamp(2030));
  ParsedDiscussionTurnPayload rev;
  rev.verdict = DiscussionTurnVerdict::AGREED;
  rev.prose = "Agreed.";
  rev.point_stances = {
      make_stance("p1", 1U, AgentProvider::CODEX, DiscussionPointStanceKind::SUPPORT, "Agreed")};
  ASSERT_TRUE(apply_discussion_turn(iter,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = p2.attempt_id,
                                        .provider = p2.provider,
                                        .role = p2.role,
                                        .payload = std::move(rev),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = 0U,
                                    },
                                    DiscussionTimestamp(2040)));
  EXPECT_EQ(iter.resolution_status, DiscussionResolutionStatus::VERIFIED);
  EXPECT_TRUE(discussion_eligible_for_autopilot_handoff(iter));
}

}  // namespace
}  // namespace moe::parent
