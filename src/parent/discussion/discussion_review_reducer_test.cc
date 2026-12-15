#include "src/parent/discussion/discussion_review_reducer.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "src/parent/discussion/discussion_reducer.h"

namespace moe::parent {
namespace {

Discussion make_handed_off_discussion() {
  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-rev-1"),
          .topic = "Implement Slice 3 IPC",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
      },
      DiscussionTimestamp(100));
  disc.state = AgentSessionState::SEEN_IDLE;
  disc.resolution_status = DiscussionResolutionStatus::VERIFIED;
  disc.burst_in_progress = false;
  disc.active_attempt_id = 0U;
  disc.active_turn_provider = std::nullopt;
  disc.active_turn_role = std::nullopt;
  disc.current_brief = "Add review_reply IPC op.";
  disc.approved_handoff_prompt = "Implement review_reply IPC op in workspace_ipc_wire.proto.";
  disc.bound_implementer_session_id = AgentSessionId("impl-sess-1");
  disc.bound_implementer_provider = AgentProvider::CODEX;
  return disc;
}

DiscussionSnapshot make_snapshot(std::string const& fp, bool const incomplete = false) {
  return DiscussionSnapshot{
      .fingerprint = SnapshotFingerprint(fp),
      .base_commit = "aaaa1111",
      .head_commit = "bbbb2222",
      .status_summary = " M file.cc\n",
      .base_to_head_patch = "",
      .staged_patch = "",
      .unstaged_patch = "+// edit\n",
      .untracked_files = {},
      .test_output = "",
      .has_changes = true,
      .incomplete = incomplete,
      .incomplete_reasons =
          incomplete ? std::vector<std::string>{"skipped binary untracked file: blob.bin"}
                     : std::vector<std::string>{},
  };
}

ParsedDiscussionTurnPayload make_pushback_finding(std::string const& id, std::uint32_t const rev,
                                                  std::string const& title,
                                                  std::string const& proposal) {
  ParsedDiscussionTurnPayload payload;
  payload.verdict = DiscussionTurnVerdict::PUSHBACK;
  payload.prose = "Found issue " + id;
  payload.disputed_decision = title;
  payload.evidence = "file.cc:10";
  payload.resolution_condition = proposal;
  payload.refs = {"file.cc:10"};
  payload.points.push_back(DiscussionDecisionPoint{
      .id = DecisionPointId(id),
      .revision = rev,
      .title = title,
      .recommendation = proposal,
  });
  payload.point_stances.push_back(DiscussionPointStance{
      .point_id = DecisionPointId(id),
      .revision = rev,
      .provider = AgentProvider::ANTIGRAVITY,
      .stance = DiscussionPointStanceKind::SUPPORT,
      .rationale = "Required for safety",
  });
  return payload;
}

TEST(DiscussionReviewReducerTest, StaleSnapshotSuppressesVerifiedAndDelivery) {
  Discussion disc = make_handed_off_discussion();
  CodingReviewStartResult const started =
      start_coding_review_checkpoint(disc, DiscussionTimestamp(200));
  if (!started.checkpoint_id.has_value()) {
    FAIL() << "expected checkpoint_id";
    return;
  }
  CheckpointId const chk_id = *started.checkpoint_id;
  EXPECT_EQ(started.reviewer_provider, AgentProvider::ANTIGRAVITY);

  // Reviewer says AGREED, but workspace changed before commit -> MUST be STALE, never VERIFIED.
  ParsedDiscussionTurnPayload agreed;
  agreed.verdict = DiscussionTurnVerdict::AGREED;
  agreed.prose = "Looks good.";
  ASSERT_TRUE(
      apply_coding_review_pass_result(disc,
                                      CodingReviewPassCommitInput{
                                          .checkpoint_id = chk_id,
                                          .pass_number = started.pass_number,
                                          .attempt_id = started.attempt_id,
                                          .snapshot = make_snapshot("fp-v1"),
                                          .post_review_fingerprint = SnapshotFingerprint("fp-v2"),
                                          .payload = agreed,
                                          .stderr_diagnostics = {},
                                      },
                                      DiscussionTimestamp(300)));
  ASSERT_NE(latest_review_checkpoint(disc), nullptr);
  EXPECT_EQ(latest_review_checkpoint(disc)->status, ReviewCheckpointStatus::STALE);
  EXPECT_NE(disc.resolution_status, DiscussionResolutionStatus::VERIFIED);

  // New checkpoint with findings -> delivery rejected if snapshot changed before send.
  CodingReviewStartResult const started2 =
      start_coding_review_checkpoint(disc, DiscussionTimestamp(400));
  if (!started2.checkpoint_id.has_value()) {
    FAIL() << "expected second checkpoint_id";
    return;
  }
  CheckpointId const chk2_id = *started2.checkpoint_id;
  ASSERT_TRUE(apply_coding_review_pass_result(
      disc,
      CodingReviewPassCommitInput{
          .checkpoint_id = chk2_id,
          .pass_number = started2.pass_number,
          .attempt_id = started2.attempt_id,
          .snapshot = make_snapshot("fp-v2"),
          .post_review_fingerprint = SnapshotFingerprint("fp-v2"),
          .payload = make_pushback_finding("f1", 1U, "Null check", "Check pointer"),
          .stderr_diagnostics = {},
      },
      DiscussionTimestamp(500)));
  EXPECT_EQ(latest_review_checkpoint(disc)->status, ReviewCheckpointStatus::FINDINGS_READY);

  CodingReviewDeliveryResult const stale_send = record_review_findings_delivered(
      disc, chk2_id, 1U, SnapshotFingerprint("fp-v3"), DiscussionTimestamp(600));
  EXPECT_FALSE(stale_send.ok);
  EXPECT_TRUE(stale_send.stale);
  EXPECT_EQ(latest_review_checkpoint(disc)->status, ReviewCheckpointStatus::STALE);
}

TEST(DiscussionReviewReducerTest, IncompleteSnapshotNeverAwardsVerified) {
  Discussion disc = make_handed_off_discussion();
  CodingReviewStartResult const started =
      start_coding_review_checkpoint(disc, DiscussionTimestamp(200));
  if (!started.checkpoint_id.has_value()) {
    FAIL() << "expected checkpoint_id";
    return;
  }
  CheckpointId const chk_id = *started.checkpoint_id;

  ParsedDiscussionTurnPayload agreed;
  agreed.verdict = DiscussionTurnVerdict::AGREED;
  agreed.prose = "All visible diffs clean.";
  ASSERT_TRUE(
      apply_coding_review_pass_result(disc,
                                      CodingReviewPassCommitInput{
                                          .checkpoint_id = chk_id,
                                          .pass_number = started.pass_number,
                                          .attempt_id = started.attempt_id,
                                          .snapshot = make_snapshot("fp-inc", /*incomplete=*/true),
                                          .post_review_fingerprint = SnapshotFingerprint("fp-inc"),
                                          .payload = agreed,
                                          .stderr_diagnostics = {},
                                      },
                                      DiscussionTimestamp(300)));
  EXPECT_EQ(latest_review_checkpoint(disc)->status, ReviewCheckpointStatus::PENDING_VERIFICATION);
  EXPECT_NE(disc.resolution_status, DiscussionResolutionStatus::VERIFIED);
}

TEST(DiscussionReviewReducerTest, RebuttalDuplicateStaleIpcAndTurn6FixedPendingVerification) {
  Discussion disc = make_handed_off_discussion();
  CodingReviewStartResult const started =
      start_coding_review_checkpoint(disc, DiscussionTimestamp(200));
  if (!started.checkpoint_id.has_value()) {
    FAIL() << "expected checkpoint_id";
    return;
  }
  CheckpointId const chk_id = *started.checkpoint_id;

  // Turn 1: Reviewer finds f1 + f2.
  ParsedDiscussionTurnPayload p1 = make_pushback_finding("f1", 1U, "Check bounds", "Clamp index");
  p1.points.push_back(DiscussionDecisionPoint{
      .id = DecisionPointId("f2"),
      .revision = 1U,
      .title = "Docstring",
      .recommendation = "Add comment",
  });
  ASSERT_TRUE(
      apply_coding_review_pass_result(disc,
                                      CodingReviewPassCommitInput{
                                          .checkpoint_id = chk_id,
                                          .pass_number = 1U,
                                          .attempt_id = started.attempt_id,
                                          .snapshot = make_snapshot("fp-1"),
                                          .post_review_fingerprint = SnapshotFingerprint("fp-1"),
                                          .payload = p1,
                                          .stderr_diagnostics = {},
                                      },
                                      DiscussionTimestamp(300)));

  CodingReviewDeliveryResult const sent = record_review_findings_delivered(
      disc, chk_id, 1U, SnapshotFingerprint("fp-1"), DiscussionTimestamp(350));
  ASSERT_TRUE(sent.ok);

  // Wrong session or wrong pass rejected.
  ImplementerReviewReplyOutcome const wrong_sess =
      apply_implementer_review_reply(disc,
                                     ImplementerReviewReplyInput{
                                         .session_id = AgentSessionId("other-sess"),
                                         .checkpoint_id = chk_id,
                                         .pass_number = 1U,
                                         .kind = ReviewReplyKind::REBUTTAL,
                                         .summary = "Nope",
                                         .finding_stances = {},
                                         .refs = {},
                                         .tests_run = {},
                                     },
                                     DiscussionTimestamp(360));
  EXPECT_EQ(wrong_sess.status, ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH);

  // Turn 2: Implementer rebuts f1 (dissent) and supports f2 -> dispatches pass 2!
  ImplementerReviewReplyOutcome const reb =
      apply_implementer_review_reply(disc,
                                     ImplementerReviewReplyInput{
                                         .session_id = AgentSessionId("impl-sess-1"),
                                         .checkpoint_id = chk_id,
                                         .pass_number = 1U,
                                         .kind = ReviewReplyKind::REBUTTAL,
                                         .summary = "Bounds already checked in caller",
                                         .finding_stances =
                                             {
                                                 ReviewFindingStance{
                                                     .finding_id = "f1",
                                                     .resolution_revision = 1U,
                                                     .stance = DiscussionPointStanceKind::DISSENT,
                                                     .rationale = "Caller guarantees invariant",
                                                 },
                                                 ReviewFindingStance{
                                                     .finding_id = "f2",
                                                     .resolution_revision = 1U,
                                                     .stance = DiscussionPointStanceKind::SUPPORT,
                                                     .rationale = "Will document",
                                                 },
                                             },
                                         .refs = {},
                                         .tests_run = {},
                                     },
                                     DiscussionTimestamp(400));
  EXPECT_EQ(reb.status, ImplementerReviewReplyStatus::ACCEPTED_DISPATCH_REVIEW);
  EXPECT_EQ(reb.next_pass_number, 2U);

  // Findings ordering: Controversial (f1) MUST come before Agreed (f2)!
  std::vector<ReviewFindingSummary> const ordered =
      compute_review_finding_summaries(*latest_review_checkpoint(disc));
  ASSERT_EQ(ordered.size(), 2U);
  EXPECT_EQ(ordered[0].finding.finding_id, "f1");
  EXPECT_EQ(ordered[0].consensus, DiscussionPointConsensus::CONTROVERSIAL);
  EXPECT_EQ(ordered[1].finding.finding_id, "f2");
  EXPECT_EQ(ordered[1].consensus, DiscussionPointConsensus::AGREED);

  // Duplicate for pass 1 is idempotently ignored!
  ImplementerReviewReplyOutcome const dup =
      apply_implementer_review_reply(disc,
                                     ImplementerReviewReplyInput{
                                         .session_id = AgentSessionId("impl-sess-1"),
                                         .checkpoint_id = chk_id,
                                         .pass_number = 1U,
                                         .kind = ReviewReplyKind::REBUTTAL,
                                         .summary = "Duplicate",
                                         .finding_stances = {},
                                         .refs = {},
                                         .tests_run = {},
                                     },
                                     DiscussionTimestamp(410));
  EXPECT_EQ(dup.status, ImplementerReviewReplyStatus::DUPLICATE_IGNORED);

  // Advance to Turn 5 (pass 3) so Turn 6 is an implementer `fixed` reply!
  // Turn 3 (pass 2 reviewer pushback on rev 2).
  ASSERT_TRUE(apply_coding_review_pass_result(
      disc,
      CodingReviewPassCommitInput{
          .checkpoint_id = chk_id,
          .pass_number = 2U,
          .attempt_id = reb.next_attempt_id,
          .snapshot = make_snapshot("fp-1"),
          .post_review_fingerprint = SnapshotFingerprint("fp-1"),
          .payload = make_pushback_finding("f1", 2U, "Check bounds", "Assert + clamp"),
          .stderr_diagnostics = {},
      },
      DiscussionTimestamp(500)));
  ASSERT_TRUE(record_review_findings_delivered(disc, chk_id, 2U, SnapshotFingerprint("fp-1"),
                                               DiscussionTimestamp(510))
                  .ok);

  // Turn 4 (pass 2 fixed -> fp-2, dispatches pass 3).
  ImplementerReviewReplyOutcome const fix4 = apply_implementer_review_reply(
      disc,
      ImplementerReviewReplyInput{
          .session_id = AgentSessionId("impl-sess-1"),
          .checkpoint_id = chk_id,
          .pass_number = 2U,
          .kind = ReviewReplyKind::FIXED,
          .summary = "Added clamp",
          .finding_stances = {},
          .refs = {},
          .tests_run = {},
          .current_snapshot_fingerprint = SnapshotFingerprint("fp-2"),
      },
      DiscussionTimestamp(600));
  ASSERT_EQ(fix4.status, ImplementerReviewReplyStatus::ACCEPTED_DISPATCH_REVIEW);
  EXPECT_EQ(fix4.next_pass_number, 3U);

  // Turn 5 (pass 3 reviewer pushback on rev 3).
  ASSERT_TRUE(apply_coding_review_pass_result(
      disc,
      CodingReviewPassCommitInput{
          .checkpoint_id = chk_id,
          .pass_number = 3U,
          .attempt_id = fix4.next_attempt_id,
          .snapshot = make_snapshot("fp-2"),
          .post_review_fingerprint = SnapshotFingerprint("fp-2"),
          .payload = make_pushback_finding("f1", 3U, "Check bounds", "Add unit test"),
          .stderr_diagnostics = {},
      },
      DiscussionTimestamp(700)));
  ASSERT_TRUE(record_review_findings_delivered(disc, chk_id, 3U, SnapshotFingerprint("fp-2"),
                                               DiscussionTimestamp(710))
                  .ok);

  // Turn 6 (pass 3 fixed -> fp-3): MUST stop at budget with PENDING_VERIFICATION (never VERIFIED)!
  ImplementerReviewReplyOutcome const fix6 = apply_implementer_review_reply(
      disc,
      ImplementerReviewReplyInput{
          .session_id = AgentSessionId("impl-sess-1"),
          .checkpoint_id = chk_id,
          .pass_number = 3U,
          .kind = ReviewReplyKind::FIXED,
          .summary = "Added unit test",
          .finding_stances = {},
          .refs = {},
          .tests_run = {},
          .current_snapshot_fingerprint = SnapshotFingerprint("fp-3"),
      },
      DiscussionTimestamp(800));
  EXPECT_EQ(fix6.status, ImplementerReviewReplyStatus::ACCEPTED_STOPPED_AT_BUDGET);
  EXPECT_EQ(latest_review_checkpoint(disc)->burst_turns_completed, 6U);
  EXPECT_EQ(latest_review_checkpoint(disc)->status, ReviewCheckpointStatus::PENDING_VERIFICATION);
  EXPECT_NE(disc.resolution_status, DiscussionResolutionStatus::VERIFIED);
}

TEST(DiscussionReviewReducerTest, StopHookFallbackChangedAndUnchangedDiff) {
  Discussion disc = make_handed_off_discussion();
  CodingReviewStartResult const started =
      start_coding_review_checkpoint(disc, DiscussionTimestamp(200));
  if (!started.checkpoint_id.has_value()) {
    FAIL() << "expected checkpoint_id";
    return;
  }
  CheckpointId const chk_id = *started.checkpoint_id;
  ASSERT_TRUE(apply_coding_review_pass_result(
      disc,
      CodingReviewPassCommitInput{
          .checkpoint_id = chk_id,
          .pass_number = 1U,
          .attempt_id = started.attempt_id,
          .snapshot = make_snapshot("fp-1"),
          .post_review_fingerprint = SnapshotFingerprint("fp-1"),
          .payload = make_pushback_finding("f1", 1U, "Handle error", "Return error"),
          .stderr_diagnostics = {},
      },
      DiscussionTimestamp(300)));
  ASSERT_TRUE(record_review_findings_delivered(disc, chk_id, 1U, SnapshotFingerprint("fp-1"),
                                               DiscussionTimestamp(310))
                  .ok);

  // Stop with unchanged diff -> clear notice, does NOT auto-launch reviewer.
  EXPECT_TRUE(handle_implementer_stop_hook(disc, AgentSessionId("impl-sess-1"),
                                           SnapshotFingerprint("fp-1"), DiscussionTimestamp(400)));
  CodingReviewCheckpoint* const chk = latest_review_checkpoint(disc);
  ASSERT_NE(chk, nullptr);
  if (!chk->status_notice.has_value()) {
    FAIL() << "expected status_notice on unchanged Stop";
    return;
  }
  EXPECT_NE(
      chk->status_notice->find("Implementer finished without diff change or structured reply"),
      std::string::npos);
  EXPECT_EQ(chk->status, ReviewCheckpointStatus::AWAITING_IMPLEMENTER);
  // Duplicate Stop for same pass ignored.
  EXPECT_FALSE(handle_implementer_stop_hook(disc, AgentSessionId("impl-sess-1"),
                                            SnapshotFingerprint("fp-1"), DiscussionTimestamp(410)));

  // Changed diff on same pass transitions to READY_FOR_MANUAL_RECHECK (no auto-launch).
  EXPECT_TRUE(handle_implementer_stop_hook(disc, AgentSessionId("impl-sess-1"),
                                           SnapshotFingerprint("fp-2"), DiscussionTimestamp(500)));
  EXPECT_EQ(chk->status, ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK);
  EXPECT_NE(disc.state, AgentSessionState::WORKING);

  // Delivery payload uses the stable `moe review-reply` command prefix (so persistent provider
  // allow rules survive MOE runtime restarts) without a trailing newline.
  std::string const payload = format_review_delivery_payload(disc, *chk);
  EXPECT_NE(payload.find("moe review-reply --checkpoint chk-1 --pass 1"), std::string::npos);
  EXPECT_FALSE(payload.empty());
  EXPECT_NE(payload.back(), '\n');
}

}  // namespace
}  // namespace moe::parent
