#pragma once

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
inline constexpr std::size_t MAX_DISCUSSION_TRAIL_ITEMS = 5U;

enum class DiscussionTurnVerdict : std::uint8_t {
  PROPOSAL,
  AGREED,
  PUSHBACK,
};

enum class DiscussionTurnRole : std::uint8_t {
  PROPOSER,
  REVIEWER,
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
};

enum class DiscussionResolutionStatus : std::uint8_t {
  IN_PROGRESS,
  VERIFIED,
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

struct Discussion {
  DiscussionId id;
  std::string topic;
  DiscussionLocation location;
  std::vector<AgentProvider> participants;
  AgentSessionState state = AgentSessionState::WORKING;
  DiscussionResolutionStatus resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  std::optional<DiscussionNeedsActionReason> needs_action_reason = std::nullopt;
  std::optional<std::string> status_detail = std::nullopt;
  bool paused = false;
  bool burst_in_progress = true;
  bool settled_before_archive = false;
  std::uint32_t burst_number = 1U;
  std::uint32_t burst_turns_completed = 0U;
  std::uint32_t brief_revision = 0U;
  std::uint32_t brief_nudge_sequence = 0U;
  std::uint64_t summary_revision = 1U;
  std::uint64_t last_seen_summary_revision = 0U;
  std::uint64_t handoff_summary_revision = 0U;
  std::uint64_t next_attempt_id = 1U;
  std::uint64_t active_attempt_id = 0U;
  std::optional<AgentProvider> active_turn_provider = std::nullopt;
  std::optional<DiscussionTurnRole> active_turn_role = std::nullopt;
  std::optional<DiscussionTimestamp> active_turn_started_at = std::nullopt;
  std::optional<AgentSessionId> bound_implementer_session_id = std::nullopt;
  std::optional<AgentProvider> bound_implementer_provider = std::nullopt;
  std::optional<std::string> approved_handoff_prompt = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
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

[[nodiscard]] constexpr std::string_view discussion_point_consensus_label(
    DiscussionPointConsensus const consensus) noexcept {
  switch (consensus) {
    case DiscussionPointConsensus::CONTROVERSIAL:
      return "Controversial";
    case DiscussionPointConsensus::PENDING:
      return "Pending";
    case DiscussionPointConsensus::AGREED:
      return "Agreed";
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

}  // namespace moe::parent
