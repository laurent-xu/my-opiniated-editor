#include "src/parent/discussion/discussion_review_reducer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/discussion/discussion_reducer.h"

namespace moe::parent {
namespace {

constexpr std::uint32_t UNCHANGED_PUSHBACK_STOP_STREAK = 2U;

std::string trim_copy(std::string_view const text) {
  return base::trim_ascii_whitespace(std::string(text));
}

int consensus_rank(DiscussionPointConsensus const consensus) noexcept {
  switch (consensus) {
    case DiscussionPointConsensus::CONTROVERSIAL:
      return 0;
    case DiscussionPointConsensus::PENDING:
      return 1;
    case DiscussionPointConsensus::AGREED:
    case DiscussionPointConsensus::SYNTHESIZED:
      return 2;
  }
  return 3;
}

void upsert_finding_stance(std::vector<ReviewFindingStance>& stances,
                           ReviewFindingStance next_stance) {
  for (ReviewFindingStance& existing : stances) {
    if (existing.finding_id == next_stance.finding_id &&
        existing.resolution_revision == next_stance.resolution_revision &&
        existing.provider == next_stance.provider) {
      existing = std::move(next_stance);
      return;
    }
  }
  stances.push_back(std::move(next_stance));
}

std::string findings_progress_signature(CodingReviewCheckpoint const& checkpoint) {
  std::ostringstream out;
  for (ReviewFinding const& f : checkpoint.findings) {
    out << f.finding_id << '@' << f.resolution_revision << '=' << f.proposed_resolution << '\n';
  }
  for (ReviewFindingStance const& st : checkpoint.finding_stances) {
    out << st.finding_id << '@' << st.resolution_revision << ':' << static_cast<int>(st.provider)
        << ':' << static_cast<int>(st.stance) << '\n';
  }
  return out.str();
}

void append_unique_user_decision(std::vector<DiscussionUserDecision>& target,
                                 DiscussionUserDecision const& incoming) {
  for (DiscussionUserDecision& existing : target) {
    if (existing.id == incoming.id) {
      existing = incoming;
      return;
    }
  }
  target.push_back(incoming);
}

CodingReviewCheckpoint* find_active_checkpoint(Discussion& discussion,
                                               CheckpointId const& checkpoint_id) noexcept {
  CodingReviewCheckpoint* const latest = latest_review_checkpoint(discussion);
  if (latest == nullptr || latest->id != checkpoint_id) {
    return nullptr;
  }
  return latest;
}

}  // namespace

std::optional<AgentProvider> resolve_coding_reviewer_provider(
    Discussion const& discussion) noexcept {
  if (!discussion.bound_implementer_provider.has_value()) {
    return std::nullopt;
  }
  AgentProvider const implementer = *discussion.bound_implementer_provider;
  if (discussion.mode == DiscussionMode::SYNTHESIS && discussion.manager_provider.has_value() &&
      *discussion.manager_provider != implementer) {
    return discussion.manager_provider;
  }
  for (AgentProvider const participant : discussion.participants) {
    if (participant != implementer) {
      return participant;
    }
  }
  return std::nullopt;
}

std::vector<ReviewFindingSummary> compute_review_finding_summaries(
    CodingReviewCheckpoint const& checkpoint) {
  std::vector<AgentProvider> const reviewers_and_impl = {
      checkpoint.reviewer_provider,
      checkpoint.implementer_provider,
  };
  std::vector<ReviewFindingSummary> summaries;
  summaries.reserve(checkpoint.findings.size());

  for (ReviewFinding const& finding : checkpoint.findings) {
    ReviewFindingSummary summary{
        .finding = finding,
        .stances = {},
        .pending_providers = {},
    };
    bool has_dissent = false;
    bool all_support = true;

    for (AgentProvider const participant : reviewers_and_impl) {
      ReviewFindingStance const* matched = nullptr;
      for (ReviewFindingStance const& st : checkpoint.finding_stances) {
        if (st.finding_id == finding.finding_id &&
            st.resolution_revision == finding.resolution_revision && st.provider == participant) {
          matched = &st;
        }
      }
      if (matched == nullptr) {
        all_support = false;
        summary.pending_providers.push_back(participant);
      } else {
        summary.stances.push_back(*matched);
        if (matched->stance == DiscussionPointStanceKind::DISSENT) {
          has_dissent = true;
          all_support = false;
        }
      }
    }

    if (has_dissent) {
      summary.consensus = DiscussionPointConsensus::CONTROVERSIAL;
    } else if (all_support) {
      summary.consensus = DiscussionPointConsensus::AGREED;
    } else {
      summary.consensus = DiscussionPointConsensus::PENDING;
    }
    summaries.push_back(std::move(summary));
  }

  std::ranges::stable_sort(summaries,
                           [](ReviewFindingSummary const& lhs, ReviewFindingSummary const& rhs) {
                             return consensus_rank(lhs.consensus) < consensus_rank(rhs.consensus);
                           });
  return summaries;
}

bool has_controversial_review_finding(CodingReviewCheckpoint const& checkpoint) {
  std::vector<ReviewFindingSummary> const summaries = compute_review_finding_summaries(checkpoint);
  return std::ranges::any_of(summaries, [](ReviewFindingSummary const& summary) {
    return summary.consensus == DiscussionPointConsensus::CONTROVERSIAL;
  });
}

CodingReviewStartResult start_coding_review_checkpoint(Discussion& discussion,
                                                       DiscussionTimestamp const now) {
  if (discussion.state == AgentSessionState::ARCHIVED) {
    return {.error = "Archived discussions cannot start a diff review."};
  }
  if (!discussion.location.is_git_repository) {
    return {.error = "Diff review requires a git repository workspace."};
  }
  if (!discussion.bound_implementer_session_id.has_value() ||
      !discussion.bound_implementer_provider.has_value()) {
    return {.error = "Hand off the discussion to an implementer before running Review diff."};
  }
  std::optional<AgentProvider> const reviewer = resolve_coding_reviewer_provider(discussion);
  if (!reviewer.has_value()) {
    return {.error = "Unable to determine cross-provider reviewer for this discussion."};
  }
  if (discussion.state == AgentSessionState::WORKING || !discussion.active_turns.empty()) {
    return {.error = "Wait for the active discussion or review turn to finish first."};
  }
  if (CodingReviewCheckpoint const* const existing = latest_review_checkpoint(discussion);
      existing != nullptr && existing->status == ReviewCheckpointStatus::REVIEWING) {
    return {.error = "A coding diff review pass is already in progress."};
  }

  CheckpointId const checkpoint_id("chk-" + std::to_string(discussion.next_checkpoint_sequence++));
  std::uint64_t const attempt_id = discussion.next_attempt_id++;

  CodingReviewCheckpoint checkpoint{
      .id = checkpoint_id,
      .pass_number = 1U,
      .burst_turns_completed = 0U,
      .unchanged_pushback_streak = 0U,
      .implementer_session_id = *discussion.bound_implementer_session_id,
      .implementer_provider = *discussion.bound_implementer_provider,
      .reviewer_provider = *reviewer,
      .status = ReviewCheckpointStatus::REVIEWING,
      .snapshot_fingerprint = std::nullopt,
      .base_commit = {},
      .head_commit = {},
      .snapshot_incomplete = false,
      .incomplete_reasons = {},
      .status_notice = std::nullopt,
      .reviewer_summary = {},
      .reviewer_refs = {},
      .findings = {},
      .finding_stances = {},
      .implementer_replies = {},
      .delivered_pass_number = 0U,
      .last_replied_pass_number = 0U,
      .stop_seen_for_pass = false,
      .active_attempt_id = attempt_id,
      .created_at = now,
      .updated_at = now,
  };
  discussion.review_checkpoints.push_back(std::move(checkpoint));

  discussion.paused = false;
  discussion.burst_in_progress = false;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = "Reviewing diff (" + checkpoint_id.value() + ", pass 1)";
  discussion.active_turns = {DiscussionActiveTurn{
      .attempt_id = attempt_id,
      .provider = *reviewer,
      .role = DiscussionTurnRole::REVIEWER,
      .started_at = now,
  }};
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;

  return CodingReviewStartResult{
      .checkpoint_id = checkpoint_id,
      .pass_number = 1U,
      .attempt_id = attempt_id,
      .reviewer_provider = reviewer,
      .error = std::nullopt,
  };
}

CodingReviewStartResult advance_coding_review_pass_on_stop(Discussion& discussion,
                                                           DiscussionTimestamp const now) {
  if (discussion.state == AgentSessionState::ARCHIVED) {
    return {.error = "Archived discussions cannot advance a diff review."};
  }
  if (discussion.state == AgentSessionState::WORKING || !discussion.active_turns.empty()) {
    return {.error = "Wait for the active discussion or review turn to finish first."};
  }
  CodingReviewCheckpoint* const checkpoint = latest_review_checkpoint(discussion);
  if (checkpoint == nullptr ||
      checkpoint->status != ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK) {
    return {.error = "No updated coding review checkpoint is ready to recheck."};
  }
  if (checkpoint->pass_number >= MAX_AUTOPILOT_REVIEW_PASSES ||
      checkpoint->burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
    return {.error = "Autopilot review pass cap reached."};
  }

  checkpoint->pass_number += 1U;
  checkpoint->stop_seen_for_pass = false;
  checkpoint->status = ReviewCheckpointStatus::REVIEWING;
  checkpoint->status_notice = std::nullopt;
  std::uint64_t const attempt_id = discussion.next_attempt_id++;
  checkpoint->active_attempt_id = attempt_id;
  checkpoint->updated_at = now;

  discussion.paused = false;
  discussion.burst_in_progress = false;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = "Autopilot re-reviewing diff (" + checkpoint->id.value() + ", pass " +
                             std::to_string(checkpoint->pass_number) + ")";
  discussion.active_turns = {DiscussionActiveTurn{
      .attempt_id = attempt_id,
      .provider = checkpoint->reviewer_provider,
      .role = DiscussionTurnRole::REVIEWER,
      .started_at = now,
  }};
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;

  return CodingReviewStartResult{
      .checkpoint_id = checkpoint->id,
      .pass_number = checkpoint->pass_number,
      .attempt_id = attempt_id,
      .reviewer_provider = checkpoint->reviewer_provider,
      .error = std::nullopt,
  };
}

std::optional<std::string> validate_coding_review_turn_payload(
    ParsedDiscussionTurnPayload const& payload) {
  if (payload.verdict == DiscussionTurnVerdict::PUSHBACK) {
    bool const has_finding_or_reason = !payload.points.empty() || !payload.new_points.empty() ||
                                       payload.disputed_decision.has_value() ||
                                       !trim_copy(payload.prose).empty();
    if (!has_finding_or_reason) {
      return "coding review PUSHBACK requires concrete findings or explanation";
    }
  }
  return std::nullopt;
}

bool apply_coding_review_pass_result(Discussion& discussion,
                                     CodingReviewPassCommitInput const& input,
                                     DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint =
      find_active_checkpoint(discussion, input.checkpoint_id);
  if (checkpoint == nullptr || checkpoint->status != ReviewCheckpointStatus::REVIEWING ||
      checkpoint->active_attempt_id == 0U || checkpoint->active_attempt_id != input.attempt_id ||
      checkpoint->pass_number != input.pass_number) {
    return false;
  }

  std::string const previous_sig = findings_progress_signature(*checkpoint);

  checkpoint->active_attempt_id = 0U;
  checkpoint->snapshot_fingerprint = input.snapshot.fingerprint;
  checkpoint->base_commit = input.snapshot.base_commit;
  checkpoint->head_commit = input.snapshot.head_commit;
  checkpoint->snapshot_incomplete = input.snapshot.incomplete;
  checkpoint->incomplete_reasons = input.snapshot.incomplete_reasons;
  checkpoint->burst_turns_completed += 1U;
  checkpoint->updated_at = now;

  discussion.active_turns.clear();
  discussion.last_activity_at = now;
  discussion.state_entered_at = now;

  // Stale-snapshot guard: if workspace files changed while the reviewer ran, suppress any
  // Verified verdict or actionable delivery and require a fresh recheck.
  if (input.post_review_fingerprint.has_value() &&
      *input.post_review_fingerprint != input.snapshot.fingerprint) {
    checkpoint->status = ReviewCheckpointStatus::STALE;
    checkpoint->status_notice =
        "Workspace changed while review ran -- run Review diff again on the current snapshot.";
    discussion.state = AgentSessionState::UNREAD_FINISHED;
    discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.needs_action_reason = std::nullopt;
    discussion.status_detail = checkpoint->status_notice;
    ++discussion.summary_revision;
    return true;
  }

  checkpoint->reviewer_summary = trim_copy(input.payload.prose);
  if (checkpoint->reviewer_summary.empty() && input.payload.brief.has_value()) {
    checkpoint->reviewer_summary = trim_copy(*input.payload.brief);
  }
  checkpoint->reviewer_refs = input.payload.refs;

  // Record deferred user decisions from the review pass if any.
  for (DiscussionUserDecision const& dec : input.payload.deferred_user_decisions) {
    append_unique_user_decision(discussion.batched_user_decisions, dec);
  }

  if (input.payload.hard_blocked) {
    if (input.payload.hard_block_kind == DiscussionHardBlockKind::OPERATIONAL) {
      checkpoint->status = ReviewCheckpointStatus::FAILED;
      checkpoint->status_notice =
          input.payload.hard_block_reason.value_or("Review blocked by operational issue.");
      discussion.state = AgentSessionState::NEEDS_ACTION;
      discussion.resolution_status = DiscussionResolutionStatus::OPERATIONAL_FAILURE;
      discussion.needs_action_reason = input.tool_denial_detected
                                           ? DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL
                                           : DiscussionNeedsActionReason::OPERATIONAL_FAILURE;
      discussion.status_detail = checkpoint->status_notice;
      discussion.last_failure_diagnostics = input.stderr_diagnostics;
    } else {
      checkpoint->status = ReviewCheckpointStatus::NEEDS_USER_ACTION;
      checkpoint->status_notice =
          input.payload.hard_block_reason.value_or("Reviewer requires user input to proceed.");
      discussion.state = AgentSessionState::NEEDS_ACTION;
      discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
      discussion.needs_action_reason = DiscussionNeedsActionReason::HARD_BLOCKED;
      discussion.status_detail = checkpoint->status_notice;
    }
    ++discussion.summary_revision;
    return true;
  }

  // Update findings from reviewer payload when provided.
  auto merge_finding_point = [&](DiscussionDecisionPoint const& pt) {
    for (ReviewFinding& existing : checkpoint->findings) {
      if (existing.finding_id == pt.id.value()) {
        existing.resolution_revision = pt.revision == 0U ? 1U : pt.revision;
        existing.title = pt.title;
        existing.proposed_resolution = pt.recommendation;
        existing.refs = input.payload.refs;
        return;
      }
    }
    checkpoint->findings.push_back(ReviewFinding{
        .finding_id = pt.id.value(),
        .resolution_revision = pt.revision == 0U ? 1U : pt.revision,
        .title = pt.title,
        .proposed_resolution = pt.recommendation,
        .refs = input.payload.refs,
    });
  };
  for (DiscussionDecisionPoint const& pt : input.payload.points) {
    merge_finding_point(pt);
  }
  for (DiscussionDecisionPoint const& pt : input.payload.new_points) {
    merge_finding_point(pt);
  }

  // Record explicit reviewer stances.
  for (DiscussionPointStance const& st : input.payload.point_stances) {
    upsert_finding_stance(checkpoint->finding_stances,
                          ReviewFindingStance{
                              .finding_id = st.point_id.value(),
                              .resolution_revision = st.revision == 0U ? 1U : st.revision,
                              .provider = checkpoint->reviewer_provider,
                              .stance = st.stance,
                              .rationale = st.rationale,
                              .alternative = st.alternative,
                              .pass_number = checkpoint->pass_number,
                          });
  }

  if (input.payload.verdict == DiscussionTurnVerdict::AGREED) {
    // Ensure reviewer explicitly supports all recorded findings on sign-off.
    for (ReviewFinding const& f : checkpoint->findings) {
      upsert_finding_stance(checkpoint->finding_stances,
                            ReviewFindingStance{
                                .finding_id = f.finding_id,
                                .resolution_revision = f.resolution_revision,
                                .provider = checkpoint->reviewer_provider,
                                .stance = DiscussionPointStanceKind::SUPPORT,
                                .rationale = "Verified by reviewer",
                                .alternative = std::nullopt,
                                .pass_number = checkpoint->pass_number,
                            });
    }
    if (checkpoint->snapshot_incomplete) {
      checkpoint->status = ReviewCheckpointStatus::PENDING_VERIFICATION;
      checkpoint->status_notice =
          "Snapshot capture was incomplete; review cannot be marked Verified.";
      discussion.state = AgentSessionState::UNREAD_FINISHED;
      discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.needs_action_reason = std::nullopt;
      discussion.status_detail = checkpoint->status_notice;
    } else {
      checkpoint->status = ReviewCheckpointStatus::VERIFIED;
      checkpoint->status_notice = std::nullopt;
      discussion.state = AgentSessionState::UNREAD_FINISHED;
      if (discussion.mode == DiscussionMode::SYNTHESIS) {
        discussion.resolution_status = is_brief_synthesized(discussion)
                                           ? DiscussionResolutionStatus::SYNTHESIZED
                                           : DiscussionResolutionStatus::UNVERIFIED_PENDING;
      } else {
        discussion.resolution_status = DiscussionResolutionStatus::VERIFIED;
      }
      discussion.needs_action_reason = std::nullopt;
      discussion.status_detail = "Diff verified (" + checkpoint->id.value() + ")";
    }
    ++discussion.summary_revision;
    return true;
  }

  // PUSHBACK (or PROPOSAL treated as actionable findings): ensure at least one finding exists.
  if (checkpoint->findings.empty()) {
    std::string const title = input.payload.disputed_decision.value_or(
        "Review finding from " +
        std::string(agent_provider_display_name(checkpoint->reviewer_provider)));
    std::string const proposal = input.payload.resolution_condition.value_or(
        checkpoint->reviewer_summary.empty() ? "Address reviewer feedback"
                                             : checkpoint->reviewer_summary);
    checkpoint->findings.push_back(ReviewFinding{
        .finding_id = "f1",
        .resolution_revision = 1U,
        .title = title,
        .proposed_resolution = proposal,
        .refs = input.payload.refs,
    });
  }
  for (ReviewFinding const& f : checkpoint->findings) {
    bool has_reviewer_stance = false;
    for (ReviewFindingStance const& st : checkpoint->finding_stances) {
      if (st.finding_id == f.finding_id && st.resolution_revision == f.resolution_revision &&
          st.provider == checkpoint->reviewer_provider) {
        has_reviewer_stance = true;
        break;
      }
    }
    if (!has_reviewer_stance) {
      upsert_finding_stance(
          checkpoint->finding_stances,
          ReviewFindingStance{
              .finding_id = f.finding_id,
              .resolution_revision = f.resolution_revision,
              .provider = checkpoint->reviewer_provider,
              .stance = DiscussionPointStanceKind::SUPPORT,
              .rationale = input.payload.evidence.value_or("Requested by reviewer"),
              .alternative = std::nullopt,
              .pass_number = checkpoint->pass_number,
          });
    }
  }

  std::string const next_sig = findings_progress_signature(*checkpoint);
  if (checkpoint->pass_number > 1U && next_sig == previous_sig) {
    checkpoint->unchanged_pushback_streak += 1U;
  } else {
    checkpoint->unchanged_pushback_streak = 0U;
  }

  bool const hit_budget = checkpoint->burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST;
  bool const diminishing_returns =
      checkpoint->unchanged_pushback_streak >= UNCHANGED_PUSHBACK_STOP_STREAK;
  if (hit_budget || diminishing_returns) {
    checkpoint->status = ReviewCheckpointStatus::PENDING_VERIFICATION;
    checkpoint->status_notice =
        hit_budget
            ? "Review burst reached 6-turn ceiling -- inspect findings or start a new Review diff."
            : "Review stopped early (diminishing returns) -- inspect unresolved findings.";
  } else {
    checkpoint->status = ReviewCheckpointStatus::FINDINGS_READY;
    checkpoint->status_notice = std::nullopt;
  }

  discussion.state = AgentSessionState::UNREAD_FINISHED;
  discussion.resolution_status = has_controversial_review_finding(*checkpoint)
                                     ? DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT
                                     : DiscussionResolutionStatus::UNVERIFIED_PENDING;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail =
      checkpoint->status_notice.value_or("Review findings ready (" + checkpoint->id.value() + ")");
  ++discussion.summary_revision;
  return true;
}

bool apply_coding_review_pass_failure(Discussion& discussion,
                                      CodingReviewPassFailureInput const& input,
                                      DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint =
      find_active_checkpoint(discussion, input.checkpoint_id);
  if (checkpoint == nullptr || checkpoint->status != ReviewCheckpointStatus::REVIEWING ||
      checkpoint->active_attempt_id == 0U || checkpoint->active_attempt_id != input.attempt_id ||
      checkpoint->pass_number != input.pass_number) {
    return false;
  }

  checkpoint->active_attempt_id = 0U;
  checkpoint->status = ReviewCheckpointStatus::FAILED;
  checkpoint->status_notice = input.message;
  checkpoint->updated_at = now;

  discussion.active_turns.clear();
  discussion.state = AgentSessionState::NEEDS_ACTION;
  discussion.resolution_status = DiscussionResolutionStatus::OPERATIONAL_FAILURE;
  discussion.needs_action_reason = input.blocking_tool_denial
                                       ? DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL
                                       : DiscussionNeedsActionReason::OPERATIONAL_FAILURE;
  discussion.status_detail = input.message;
  discussion.last_failure_diagnostics = input.stderr_diagnostics;
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

bool cancel_active_coding_review_pass(Discussion& discussion, DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint = latest_review_checkpoint(discussion);
  if (checkpoint == nullptr || checkpoint->status != ReviewCheckpointStatus::REVIEWING ||
      checkpoint->active_attempt_id == 0U) {
    return false;
  }
  checkpoint->active_attempt_id = 0U;
  checkpoint->status = ReviewCheckpointStatus::FAILED;
  checkpoint->status_notice = "Review pass canceled.";
  checkpoint->updated_at = now;

  discussion.active_turns.clear();
  discussion.state = AgentSessionState::UNREAD_FINISHED;
  discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = checkpoint->status_notice;
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

CodingReviewDeliveryResult record_review_findings_delivered(
    Discussion& discussion, CheckpointId const& checkpoint_id, std::uint32_t const pass_number,
    SnapshotFingerprint const& current_fingerprint, DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint = find_active_checkpoint(discussion, checkpoint_id);
  if (checkpoint == nullptr || checkpoint->pass_number != pass_number) {
    return {.ok = false, .stale = false, .error = "Review checkpoint or pass is no longer active."};
  }
  if (checkpoint->status != ReviewCheckpointStatus::FINDINGS_READY) {
    return {.ok = false,
            .stale = checkpoint->status == ReviewCheckpointStatus::STALE,
            .error = "Review findings are not ready to send for this checkpoint."};
  }
  if (!checkpoint->snapshot_fingerprint.has_value() ||
      *checkpoint->snapshot_fingerprint != current_fingerprint) {
    checkpoint->status = ReviewCheckpointStatus::STALE;
    checkpoint->status_notice =
        "Workspace changed before findings were sent -- run Review diff again.";
    checkpoint->updated_at = now;
    discussion.status_detail = checkpoint->status_notice;
    ++discussion.summary_revision;
    discussion.last_activity_at = now;
    return {.ok = false, .stale = true, .error = *checkpoint->status_notice};
  }

  checkpoint->status = ReviewCheckpointStatus::AWAITING_IMPLEMENTER;
  checkpoint->delivered_pass_number = pass_number;
  checkpoint->stop_seen_for_pass = false;
  checkpoint->status_notice = std::nullopt;
  checkpoint->updated_at = now;
  discussion.status_detail = "Findings sent to implementer (" + checkpoint->id.value() + ", pass " +
                             std::to_string(pass_number) + ")";
  ++discussion.summary_revision;
  discussion.last_activity_at = now;
  return {.ok = true, .stale = false, .error = {}};
}

bool mark_review_checkpoint_stale(Discussion& discussion, CheckpointId const& checkpoint_id,
                                  std::uint32_t const pass_number, std::string reason,
                                  DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint = find_active_checkpoint(discussion, checkpoint_id);
  if (checkpoint == nullptr || checkpoint->pass_number != pass_number) {
    return false;
  }
  checkpoint->status = ReviewCheckpointStatus::STALE;
  checkpoint->status_notice = std::move(reason);
  checkpoint->updated_at = now;
  discussion.status_detail = checkpoint->status_notice;
  ++discussion.summary_revision;
  discussion.last_activity_at = now;
  return true;
}

ImplementerReviewReplyOutcome apply_implementer_review_reply(
    Discussion& discussion, ImplementerReviewReplyInput const& input,
    DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint =
      find_active_checkpoint(discussion, input.checkpoint_id);
  if (checkpoint == nullptr) {
    return {.status = ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH,
            .message = "unknown or inactive review checkpoint"};
  }
  if (checkpoint->implementer_session_id != input.session_id) {
    return {.status = ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH,
            .message = "session_id does not match bound implementer"};
  }
  // Exact same-pass duplicate check (idempotent ignore, never double-trigger).
  if (input.pass_number == checkpoint->last_replied_pass_number &&
      checkpoint->last_replied_pass_number > 0U) {
    return {.status = ImplementerReviewReplyStatus::DUPLICATE_IGNORED,
            .message = "duplicate_ignored"};
  }
  if (input.pass_number != checkpoint->pass_number) {
    return {.status = ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH,
            .message = "stale or mismatched pass_number"};
  }
  bool const awaiting_reply =
      checkpoint->status == ReviewCheckpointStatus::AWAITING_IMPLEMENTER ||
      checkpoint->status == ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK;
  if (!awaiting_reply) {
    return {.status = ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH,
            .message = "checkpoint is not awaiting an implementer reply"};
  }

  checkpoint->last_replied_pass_number = input.pass_number;
  checkpoint->burst_turns_completed += 1U;
  checkpoint->updated_at = now;

  std::vector<ReviewFindingStance> normalized_stances;
  normalized_stances.reserve(input.finding_stances.size());
  for (ReviewFindingStance st : input.finding_stances) {
    st.provider = checkpoint->implementer_provider;
    st.pass_number = input.pass_number;
    upsert_finding_stance(checkpoint->finding_stances, st);
    normalized_stances.push_back(std::move(st));
  }

  checkpoint->implementer_replies.push_back(ImplementerReviewReply{
      .pass_number = input.pass_number,
      .kind = input.kind,
      .summary = input.summary,
      .finding_stances = std::move(normalized_stances),
      .refs = input.refs,
      .tests_run = input.tests_run,
      .created_at = now,
  });

  discussion.last_activity_at = now;
  discussion.state_entered_at = now;

  if (input.kind == ReviewReplyKind::NEED_USER) {
    checkpoint->status = ReviewCheckpointStatus::NEEDS_USER_ACTION;
    checkpoint->status_notice = "Implementer needs user input: " + trim_copy(input.summary);
    discussion.state = AgentSessionState::NEEDS_ACTION;
    discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
    discussion.needs_action_reason = DiscussionNeedsActionReason::HARD_BLOCKED;
    discussion.status_detail = checkpoint->status_notice;
    ++discussion.summary_revision;
    return {.status = ImplementerReviewReplyStatus::ACCEPTED_NEEDS_USER, .message = "accepted"};
  }

  if (input.kind == ReviewReplyKind::FIXED) {
    bool const fingerprint_changed =
        input.current_snapshot_fingerprint.has_value() &&
        checkpoint->snapshot_fingerprint.has_value() &&
        *input.current_snapshot_fingerprint != *checkpoint->snapshot_fingerprint;
    if (!fingerprint_changed) {
      checkpoint->status = ReviewCheckpointStatus::PENDING_VERIFICATION;
      checkpoint->status_notice =
          "Implementer reported fixed without workspace diff change -- inspect pane or recheck.";
      discussion.state = AgentSessionState::UNREAD_FINISHED;
      discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.needs_action_reason = std::nullopt;
      discussion.status_detail = checkpoint->status_notice;
      ++discussion.summary_revision;
      return {.status = ImplementerReviewReplyStatus::ACCEPTED_NO_DIFF_CHANGE,
              .message = "accepted"};
    }
    if (checkpoint->burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
      // Turn-6 fixed reply: never exceed 6 turns and never award Verified solely on self-report.
      checkpoint->status = ReviewCheckpointStatus::PENDING_VERIFICATION;
      checkpoint->status_notice =
          "Fix reported at Turn 6 budget -- Pending verification (run Review diff to verify).";
      discussion.state = AgentSessionState::UNREAD_FINISHED;
      discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.needs_action_reason = std::nullopt;
      discussion.status_detail = checkpoint->status_notice;
      ++discussion.summary_revision;
      return {.status = ImplementerReviewReplyStatus::ACCEPTED_STOPPED_AT_BUDGET,
              .message = "accepted"};
    }
  } else if (checkpoint->burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
    checkpoint->status = ReviewCheckpointStatus::PENDING_VERIFICATION;
    checkpoint->status_notice =
        "Rebuttal reached 6-turn ceiling -- inspect findings or start a new Review diff.";
    discussion.state = AgentSessionState::UNREAD_FINISHED;
    discussion.resolution_status = has_controversial_review_finding(*checkpoint)
                                       ? DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT
                                       : DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.needs_action_reason = std::nullopt;
    discussion.status_detail = checkpoint->status_notice;
    ++discussion.summary_revision;
    return {.status = ImplementerReviewReplyStatus::ACCEPTED_STOPPED_AT_BUDGET,
            .message = "accepted"};
  }

  // Budget remains: advance pass_number and dispatch a fresh reviewer pass!
  checkpoint->pass_number += 1U;
  checkpoint->stop_seen_for_pass = false;
  checkpoint->status = ReviewCheckpointStatus::REVIEWING;
  checkpoint->status_notice = std::nullopt;
  std::uint64_t const attempt_id = discussion.next_attempt_id++;
  checkpoint->active_attempt_id = attempt_id;

  discussion.paused = false;
  discussion.burst_in_progress = false;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = "Re-reviewing diff (" + checkpoint->id.value() + ", pass " +
                             std::to_string(checkpoint->pass_number) + ")";
  discussion.active_turns = {DiscussionActiveTurn{
      .attempt_id = attempt_id,
      .provider = checkpoint->reviewer_provider,
      .role = DiscussionTurnRole::REVIEWER,
      .started_at = now,
  }};
  ++discussion.summary_revision;

  return ImplementerReviewReplyOutcome{
      .status = ImplementerReviewReplyStatus::ACCEPTED_DISPATCH_REVIEW,
      .message = "accepted",
      .next_pass_number = checkpoint->pass_number,
      .next_attempt_id = attempt_id,
      .reviewer_provider = checkpoint->reviewer_provider,
  };
}

bool handle_implementer_stop_hook(Discussion& discussion, AgentSessionId const& session_id,
                                  std::optional<SnapshotFingerprint> const& current_fingerprint,
                                  DiscussionTimestamp const now) {
  CodingReviewCheckpoint* const checkpoint = latest_review_checkpoint(discussion);
  if (checkpoint == nullptr || checkpoint->implementer_session_id != session_id ||
      checkpoint->status != ReviewCheckpointStatus::AWAITING_IMPLEMENTER) {
    return false;
  }
  if (checkpoint->last_replied_pass_number >= checkpoint->pass_number) {
    return false;
  }

  bool const diff_changed = current_fingerprint.has_value() &&
                            checkpoint->snapshot_fingerprint.has_value() &&
                            *current_fingerprint != *checkpoint->snapshot_fingerprint;
  if (checkpoint->stop_seen_for_pass && !diff_changed) {
    return false;
  }

  checkpoint->stop_seen_for_pass = true;
  checkpoint->updated_at = now;
  if (diff_changed) {
    checkpoint->status = ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK;
    checkpoint->status_notice =
        "Implementer finished with updated diff -- ready for manual recheck.";
  } else {
    checkpoint->status_notice =
        "Implementer finished without diff change or structured reply -- inspect pane or recheck";
  }

  discussion.state = AgentSessionState::UNREAD_FINISHED;
  discussion.resolution_status = has_controversial_review_finding(*checkpoint)
                                     ? DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT
                                     : DiscussionResolutionStatus::UNVERIFIED_PENDING;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = checkpoint->status_notice;
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

std::string format_review_delivery_payload(Discussion const& discussion,
                                           CodingReviewCheckpoint const& checkpoint) {
  std::ostringstream out;
  out << "[MOE Review Findings | discussion=" << discussion.id.value()
      << " | checkpoint=" << checkpoint.id.value() << " | pass=" << checkpoint.pass_number
      << " | reviewer=" << agent_provider_display_name(checkpoint.reviewer_provider) << "]\n\n";
  if (!checkpoint.reviewer_summary.empty()) {
    out << checkpoint.reviewer_summary << "\n\n";
  }
  std::vector<ReviewFindingSummary> const summaries = compute_review_finding_summaries(checkpoint);
  if (!summaries.empty()) {
    out << "Findings:\n";
    for (ReviewFindingSummary const& item : summaries) {
      out << "- (" << item.finding.finding_id << "@" << item.finding.resolution_revision << ") ["
          << discussion_point_consensus_label(item.consensus) << "] " << item.finding.title << ": "
          << item.finding.proposed_resolution << "\n";
    }
    out << "\n";
  }
  if (discussion.autopilot_enabled) {
    out << "Autopilot is ON: fix the valid findings directly in the workspace and finish your "
           "turn; MOE will automatically re-review your updated diff when you stop.\n"
           "Only run the command below if you need to rebut a finding or ask the user:\n"
        << "moe review-reply"
        << " --checkpoint " << checkpoint.id.value() << " --pass " << checkpoint.pass_number
        << " --session-id " << checkpoint.implementer_session_id.value()
        << " --kind <rebuttal|need_user>"
        << " --summary \"<concise summary>\"";
  } else {
    out << "After addressing or rebutting these findings, report back via:\n"
        << "moe review-reply"
        << " --checkpoint " << checkpoint.id.value() << " --pass " << checkpoint.pass_number
        << " --session-id " << checkpoint.implementer_session_id.value()
        << " --kind <fixed|rebuttal|need_user>"
        << " --summary \"<concise summary>\"";
  }
  if (!summaries.empty()) {
    out << " --stance \"" << summaries.front().finding.finding_id << "@"
        << summaries.front().finding.resolution_revision
        << ":<support|dissent>:<one-line rationale>\"";
  }
  return out.str();
}

}  // namespace moe::parent
