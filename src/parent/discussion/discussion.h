#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion_id.h"

namespace moe::parent {

inline constexpr std::uint32_t MAX_DISCUSSION_TURNS_PER_BURST = 6U;
inline constexpr std::uint32_t MAX_AUTOPILOT_REVIEW_PASSES = 4U;
inline constexpr std::size_t MAX_DISCUSSION_TRAIL_ITEMS = 5U;

enum class DiscussionMode : std::uint8_t {
  SYNTHESIS,
  ITERATIVE,
};

enum class DiscussionTurnVerdict : std::uint8_t {
  PROPOSAL,
  AGREED,
  PUSHBACK,
};

enum class DiscussionTurnRole : std::uint8_t {
  PROPOSER,
  REVIEWER,
  CONTRIBUTOR,
  SYNTHESIZER,
};

enum class DiscussionHardBlockKind : std::uint8_t {
  USER_DECISION,
  OPERATIONAL,
};

enum class DiscussionPointStanceKind : std::uint8_t {
  SUPPORT,
  DISSENT,
};

enum class DiscussionPointConsensus : std::uint8_t {
  CONTROVERSIAL,
  PENDING,
  AGREED,
  SYNTHESIZED,
};

enum class DiscussionResolutionStatus : std::uint8_t {
  IN_PROGRESS,
  VERIFIED,
  SYNTHESIZED,
  RECOMMENDATION_WITH_DISSENT,
  UNVERIFIED_PENDING,
  NEEDS_USER_DECISION,
  OPERATIONAL_FAILURE,
  INTERRUPTED,
};

enum class DiscussionNeedsActionReason : std::uint8_t {
  BATCHED_USER_DECISION,
  HARD_BLOCKED,
  OPERATIONAL_FAILURE,
  INTERRUPTED,
  BLOCKING_TOOL_DENIAL,
};

enum class ReviewCheckpointStatus : std::uint8_t {
  REVIEWING,
  VERIFIED,
  FINDINGS_READY,
  AWAITING_IMPLEMENTER,
  PENDING_VERIFICATION,
  READY_FOR_MANUAL_RECHECK,
  STALE,
  NEEDS_USER_ACTION,
  FAILED,
};

enum class ReviewReplyKind : std::uint8_t {
  FIXED,
  REBUTTAL,
  NEED_USER,
};

struct ReviewFindingStance {
  std::string finding_id;
  std::uint32_t resolution_revision = 1U;
  AgentProvider provider = AgentProvider::CODEX;
  DiscussionPointStanceKind stance = DiscussionPointStanceKind::SUPPORT;
  std::string rationale;
  std::optional<std::string> alternative = std::nullopt;
  std::uint32_t pass_number = 1U;

  [[nodiscard]] friend bool operator==(ReviewFindingStance const& lhs,
                                       ReviewFindingStance const& rhs) = default;
};

struct ReviewFinding {
  std::string finding_id;
  std::uint32_t resolution_revision = 1U;
  std::string title;
  std::string proposed_resolution;
  std::vector<std::string> refs;

  [[nodiscard]] friend bool operator==(ReviewFinding const& lhs,
                                       ReviewFinding const& rhs) = default;
};

struct ReviewFindingSummary {
  ReviewFinding finding;
  DiscussionPointConsensus consensus = DiscussionPointConsensus::PENDING;
  std::vector<ReviewFindingStance> stances;
  std::vector<AgentProvider> pending_providers;

  [[nodiscard]] friend bool operator==(ReviewFindingSummary const& lhs,
                                       ReviewFindingSummary const& rhs) = default;
};

struct ImplementerReviewReply {
  std::uint32_t pass_number = 1U;
  ReviewReplyKind kind = ReviewReplyKind::FIXED;
  std::string summary;
  std::vector<ReviewFindingStance> finding_stances;
  std::vector<std::string> refs;
  std::vector<std::string> tests_run;
  DiscussionTimestamp created_at = DiscussionTimestamp(0);

  [[nodiscard]] friend bool operator==(ImplementerReviewReply const& lhs,
                                       ImplementerReviewReply const& rhs) = default;
};

struct CodingReviewCheckpoint {
  CheckpointId id;
  std::uint32_t pass_number = 1U;
  std::uint32_t burst_turns_completed = 0U;
  std::uint32_t unchanged_pushback_streak = 0U;
  AgentSessionId implementer_session_id;
  AgentProvider implementer_provider = AgentProvider::CODEX;
  AgentProvider reviewer_provider = AgentProvider::ANTIGRAVITY;
  ReviewCheckpointStatus status = ReviewCheckpointStatus::REVIEWING;
  std::optional<SnapshotFingerprint> snapshot_fingerprint = std::nullopt;
  std::string base_commit;
  std::string head_commit;
  bool snapshot_incomplete = false;
  std::vector<std::string> incomplete_reasons;
  std::optional<std::string> status_notice = std::nullopt;
  std::string reviewer_summary;
  std::vector<std::string> reviewer_refs;
  std::vector<ReviewFinding> findings;
  std::vector<ReviewFindingStance> finding_stances;
  std::vector<ImplementerReviewReply> implementer_replies;
  std::uint32_t delivered_pass_number = 0U;
  std::uint32_t last_replied_pass_number = 0U;
  bool stop_seen_for_pass = false;
  std::uint64_t active_attempt_id = 0U;
  DiscussionTimestamp created_at = DiscussionTimestamp(0);
  DiscussionTimestamp updated_at = DiscussionTimestamp(0);

  [[nodiscard]] friend bool operator==(CodingReviewCheckpoint const& lhs,
                                       CodingReviewCheckpoint const& rhs) = default;
};

struct DiscussionLocation {
  std::string tray_key;
  std::string tray_label;
  std::filesystem::path workspace_path;
  bool is_git_repository = true;

  [[nodiscard]] friend bool operator==(DiscussionLocation const& lhs,
                                       DiscussionLocation const& rhs) = default;
};

struct DiscussionDecisionPoint {
  DecisionPointId id;
  std::uint32_t revision = 1U;
  std::string title;
  std::string recommendation;
  std::optional<AgentProvider> raised_by = std::nullopt;
  bool outside_signed_off_brief = false;

  [[nodiscard]] friend bool operator==(DiscussionDecisionPoint const& lhs,
                                       DiscussionDecisionPoint const& rhs) = default;
};

struct DiscussionPointStance {
  DecisionPointId point_id;
  std::uint32_t revision = 1U;
  std::uint32_t brief_revision = 0U;
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionPointStanceKind stance = DiscussionPointStanceKind::SUPPORT;
  std::string rationale;
  std::optional<std::string> alternative = std::nullopt;
  std::uint32_t turn_number = 0U;

  [[nodiscard]] friend bool operator==(DiscussionPointStance const& lhs,
                                       DiscussionPointStance const& rhs) = default;
};

struct DiscussionPointSummary {
  DiscussionDecisionPoint point;
  DiscussionPointConsensus consensus = DiscussionPointConsensus::PENDING;
  std::vector<DiscussionPointStance> stances;
  std::vector<AgentProvider> pending_providers;

  [[nodiscard]] friend bool operator==(DiscussionPointSummary const& lhs,
                                       DiscussionPointSummary const& rhs) = default;
};

struct DiscussionTrailItem {
  std::string title;
  std::string attribution;
  std::string summary;
  std::vector<std::uint32_t> source_turns;

  [[nodiscard]] friend bool operator==(DiscussionTrailItem const& lhs,
                                       DiscussionTrailItem const& rhs) = default;
};

struct DiscussionUserDecision {
  std::string id;
  std::string question;
  std::vector<std::string> options;
  std::string recommendation;
  std::uint32_t raised_at_nudge_sequence = 0U;

  [[nodiscard]] friend bool operator==(DiscussionUserDecision const& lhs,
                                       DiscussionUserDecision const& rhs) = default;
};

struct DiscussionUserNudge {
  std::uint32_t sequence = 0U;
  std::string message;
  std::vector<std::string> answered_decision_ids;
  DiscussionTimestamp created_at = DiscussionTimestamp(0);
  bool addressed = false;

  [[nodiscard]] friend bool operator==(DiscussionUserNudge const& lhs,
                                       DiscussionUserNudge const& rhs) = default;
};

struct DiscussionTurn {
  std::uint32_t turn_number = 0U;
  std::uint32_t burst_number = 0U;
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  DiscussionTurnVerdict verdict = DiscussionTurnVerdict::PROPOSAL;
  bool hard_blocked = false;
  DiscussionHardBlockKind hard_block_kind = DiscussionHardBlockKind::USER_DECISION;
  std::optional<std::string> hard_block_reason = std::nullopt;
  std::string prose;
  std::optional<std::string> brief = std::nullopt;
  std::optional<std::string> disputed_decision = std::nullopt;
  std::optional<std::string> evidence = std::nullopt;
  std::optional<std::string> resolution_condition = std::nullopt;
  std::vector<std::string> refs;
  std::vector<std::string> working_assumptions;
  std::vector<DiscussionUserDecision> deferred_user_decisions;
  std::vector<DiscussionDecisionPoint> points;
  std::vector<DiscussionPointStance> point_stances;
  std::vector<DiscussionDecisionPoint> new_points;
  std::vector<DiscussionTrailItem> trail;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
  std::uint32_t brief_revision = 0U;
  DiscussionTimestamp created_at = DiscussionTimestamp(0);

  [[nodiscard]] friend bool operator==(DiscussionTurn const& lhs,
                                       DiscussionTurn const& rhs) = default;
};

struct DiscussionLiveProgress {
  std::uint64_t attempt_id = 0U;
  std::string current_activity;
  std::vector<std::string> recent_activities;
  DiscussionTimestamp updated_at = DiscussionTimestamp(0);
  std::uint32_t step_count = 0U;

  [[nodiscard]] friend bool operator==(DiscussionLiveProgress const& lhs,
                                       DiscussionLiveProgress const& rhs) = default;
};

struct DiscussionActiveTurn {
  std::uint64_t attempt_id = 0U;
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  std::optional<DiscussionTimestamp> started_at = std::nullopt;

  [[nodiscard]] friend bool operator==(DiscussionActiveTurn const& lhs,
                                       DiscussionActiveTurn const& rhs) = default;
};

struct Discussion {
  DiscussionId id;
  std::string topic;
  DiscussionLocation location;
  DiscussionMode mode = DiscussionMode::SYNTHESIS;
  std::optional<AgentProvider> manager_provider = std::nullopt;
  std::vector<AgentProvider> participants;
  AgentSessionState state = AgentSessionState::WORKING;
  DiscussionResolutionStatus resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  std::optional<DiscussionNeedsActionReason> needs_action_reason = std::nullopt;
  std::optional<std::string> status_detail = std::nullopt;
  bool paused = false;
  bool burst_in_progress = true;
  bool settled_before_archive = false;
  bool autopilot_enabled = false;
  std::optional<AgentProvider> autopilot_implementer_provider = std::nullopt;
  std::uint32_t burst_number = 1U;
  std::uint32_t burst_turns_completed = 0U;
  std::uint32_t brief_revision = 0U;
  std::uint32_t brief_nudge_sequence = 0U;
  std::uint64_t summary_revision = 1U;
  std::uint64_t last_seen_summary_revision = 0U;
  std::uint64_t handoff_summary_revision = 0U;
  std::uint64_t autopilot_handoff_attempted_revision = 0U;
  std::uint64_t next_attempt_id = 1U;
  std::vector<DiscussionActiveTurn> active_turns;
  std::optional<AgentSessionId> bound_implementer_session_id = std::nullopt;
  std::optional<AgentProvider> bound_implementer_provider = std::nullopt;
  std::optional<std::string> approved_handoff_prompt = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::optional<std::string> implementer_start_commit = std::nullopt;
  std::optional<std::string> explicit_diff_base = std::nullopt;
  std::uint32_t next_checkpoint_sequence = 1U;
  std::vector<CodingReviewCheckpoint> review_checkpoints;
  std::string current_brief;
  std::vector<DiscussionDecisionPoint> current_points;
  std::vector<DiscussionPointStance> current_stances;
  std::vector<std::string> current_refs;
  std::vector<std::string> working_assumptions;
  std::vector<DiscussionUserDecision> batched_user_decisions;
  std::vector<DiscussionTrailItem> curated_trail;
  std::vector<DiscussionTurn> turns;
  std::vector<DiscussionUserNudge> nudges;
  std::string last_failure_diagnostics;
  DiscussionTimestamp state_entered_at = DiscussionTimestamp(0);
  DiscussionTimestamp last_activity_at = DiscussionTimestamp(0);

  [[nodiscard]] friend bool operator==(Discussion const& lhs, Discussion const& rhs) = default;
};

[[nodiscard]] constexpr std::string_view discussion_mode_label(DiscussionMode const mode) noexcept {
  switch (mode) {
    case DiscussionMode::SYNTHESIS:
      return "Synthesis";
    case DiscussionMode::ITERATIVE:
      return "Back-and-forth";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view discussion_mode_wire_name(
    DiscussionMode const mode) noexcept {
  switch (mode) {
    case DiscussionMode::SYNTHESIS:
      return "synthesis";
    case DiscussionMode::ITERATIVE:
      return "iterative";
  }
  return "synthesis";
}

[[nodiscard]] constexpr std::string_view discussion_point_consensus_label(
    DiscussionPointConsensus const consensus) noexcept {
  switch (consensus) {
    case DiscussionPointConsensus::CONTROVERSIAL:
      return "Controversial";
    case DiscussionPointConsensus::PENDING:
      return "Pending";
    case DiscussionPointConsensus::AGREED:
      return "Agreed";
    case DiscussionPointConsensus::SYNTHESIZED:
      return "Synthesized";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view discussion_stance_label(
    DiscussionPointStanceKind const stance) noexcept {
  switch (stance) {
    case DiscussionPointStanceKind::SUPPORT:
      return "Support";
    case DiscussionPointStanceKind::DISSENT:
      return "Dissent";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view discussion_resolution_status_label(
    DiscussionResolutionStatus const status) noexcept {
  switch (status) {
    case DiscussionResolutionStatus::IN_PROGRESS:
      return "Working";
    case DiscussionResolutionStatus::VERIFIED:
      return "Verified";
    case DiscussionResolutionStatus::SYNTHESIZED:
      return "Synthesized";
    case DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT:
      return "Recommendation with dissent";
    case DiscussionResolutionStatus::UNVERIFIED_PENDING:
      return "Pending stances";
    case DiscussionResolutionStatus::NEEDS_USER_DECISION:
      return "Decisions needed";
    case DiscussionResolutionStatus::OPERATIONAL_FAILURE:
      return "Needs recovery";
    case DiscussionResolutionStatus::INTERRUPTED:
      return "Interrupted - retry turn";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view discussion_resolution_wire_name(
    DiscussionResolutionStatus const status) noexcept {
  switch (status) {
    case DiscussionResolutionStatus::IN_PROGRESS:
      return "inProgress";
    case DiscussionResolutionStatus::VERIFIED:
      return "verified";
    case DiscussionResolutionStatus::SYNTHESIZED:
      return "synthesized";
    case DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT:
      return "recommendationWithDissent";
    case DiscussionResolutionStatus::UNVERIFIED_PENDING:
      return "unverifiedPending";
    case DiscussionResolutionStatus::NEEDS_USER_DECISION:
      return "needsUserDecision";
    case DiscussionResolutionStatus::OPERATIONAL_FAILURE:
      return "operationalFailure";
    case DiscussionResolutionStatus::INTERRUPTED:
      return "interrupted";
  }
  return "inProgress";
}

[[nodiscard]] constexpr std::string_view discussion_needs_action_reason_label(
    DiscussionNeedsActionReason const reason) noexcept {
  switch (reason) {
    case DiscussionNeedsActionReason::BATCHED_USER_DECISION:
      return "Decisions needed";
    case DiscussionNeedsActionReason::HARD_BLOCKED:
      return "Blocked - input required";
    case DiscussionNeedsActionReason::OPERATIONAL_FAILURE:
      return "Turn failed - retry required";
    case DiscussionNeedsActionReason::INTERRUPTED:
      return "Interrupted - retry turn";
    case DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL:
      return "Tool denied - check permissions";
  }
  return "Action required";
}

[[nodiscard]] constexpr std::string_view review_checkpoint_status_label(
    ReviewCheckpointStatus const status) noexcept {
  switch (status) {
    case ReviewCheckpointStatus::REVIEWING:
      return "Reviewing diff";
    case ReviewCheckpointStatus::VERIFIED:
      return "Verified";
    case ReviewCheckpointStatus::FINDINGS_READY:
      return "Findings ready";
    case ReviewCheckpointStatus::AWAITING_IMPLEMENTER:
      return "Awaiting implementer";
    case ReviewCheckpointStatus::PENDING_VERIFICATION:
      return "Pending verification";
    case ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK:
      return "Ready for manual recheck";
    case ReviewCheckpointStatus::STALE:
      return "Stale snapshot";
    case ReviewCheckpointStatus::NEEDS_USER_ACTION:
      return "Needs action";
    case ReviewCheckpointStatus::FAILED:
      return "Review failed";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view review_checkpoint_status_wire_name(
    ReviewCheckpointStatus const status) noexcept {
  switch (status) {
    case ReviewCheckpointStatus::REVIEWING:
      return "reviewing";
    case ReviewCheckpointStatus::VERIFIED:
      return "verified";
    case ReviewCheckpointStatus::FINDINGS_READY:
      return "findingsReady";
    case ReviewCheckpointStatus::AWAITING_IMPLEMENTER:
      return "awaitingImplementer";
    case ReviewCheckpointStatus::PENDING_VERIFICATION:
      return "pendingVerification";
    case ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK:
      return "readyForManualRecheck";
    case ReviewCheckpointStatus::STALE:
      return "stale";
    case ReviewCheckpointStatus::NEEDS_USER_ACTION:
      return "needsUserAction";
    case ReviewCheckpointStatus::FAILED:
      return "failed";
  }
  return "failed";
}

[[nodiscard]] constexpr std::string_view review_reply_kind_wire_name(
    ReviewReplyKind const kind) noexcept {
  switch (kind) {
    case ReviewReplyKind::FIXED:
      return "fixed";
    case ReviewReplyKind::REBUTTAL:
      return "rebuttal";
    case ReviewReplyKind::NEED_USER:
      return "need_user";
  }
  return "fixed";
}

[[nodiscard]] inline std::vector<AgentProvider> discussion_eligible_providers(
    Discussion const& discussion) {
  std::vector<AgentProvider> providers;
  if (discussion.mode == DiscussionMode::SYNTHESIS && discussion.manager_provider.has_value()) {
    providers.push_back(*discussion.manager_provider);
  }
  for (AgentProvider const participant : discussion.participants) {
    if (std::ranges::find(providers, participant) == providers.end()) {
      providers.push_back(participant);
    }
  }
  return providers;
}

[[nodiscard]] inline CodingReviewCheckpoint const* latest_review_checkpoint(
    Discussion const& discussion) noexcept {
  return discussion.review_checkpoints.empty() ? nullptr : &discussion.review_checkpoints.back();
}

[[nodiscard]] inline CodingReviewCheckpoint* latest_review_checkpoint(
    Discussion& discussion) noexcept {
  return discussion.review_checkpoints.empty() ? nullptr : &discussion.review_checkpoints.back();
}

}  // namespace moe::parent
