#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_snapshot.h"
#include "src/parent/discussion/discussion_turn_parser.h"

namespace moe::parent {

struct CodingReviewStartResult {
  std::optional<CheckpointId> checkpoint_id = std::nullopt;
  std::uint32_t pass_number = 0U;
  std::uint64_t attempt_id = 0U;
  std::optional<AgentProvider> reviewer_provider = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

struct CodingReviewPassCommitInput {
  CheckpointId checkpoint_id;
  std::uint32_t pass_number = 1U;
  std::uint64_t attempt_id = 0U;
  DiscussionSnapshot snapshot;
  std::optional<SnapshotFingerprint> post_review_fingerprint = std::nullopt;
  ParsedDiscussionTurnPayload payload;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
};

struct CodingReviewPassFailureInput {
  CheckpointId checkpoint_id;
  std::uint32_t pass_number = 1U;
  std::uint64_t attempt_id = 0U;
  std::string message;
  std::string stderr_diagnostics;
  bool blocking_tool_denial = false;
};

struct CodingReviewDeliveryResult {
  bool ok = false;
  bool stale = false;
  std::string error;
};

struct ImplementerReviewReplyInput {
  AgentSessionId session_id;
  CheckpointId checkpoint_id;
  std::uint32_t pass_number = 1U;
  ReviewReplyKind kind = ReviewReplyKind::FIXED;
  std::string summary;
  std::vector<ReviewFindingStance> finding_stances;
  std::vector<std::string> refs;
  std::vector<std::string> tests_run;
  std::optional<SnapshotFingerprint> current_snapshot_fingerprint = std::nullopt;
};

enum class ImplementerReviewReplyStatus : std::uint8_t {
  ACCEPTED_DISPATCH_REVIEW,
  ACCEPTED_STOPPED_AT_BUDGET,
  ACCEPTED_NO_DIFF_CHANGE,
  ACCEPTED_NEEDS_USER,
  DUPLICATE_IGNORED,
  REJECTED_STALE_OR_MISMATCH,
};

struct ImplementerReviewReplyOutcome {
  ImplementerReviewReplyStatus status = ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH;
  std::string message;
  std::uint32_t next_pass_number = 0U;
  std::uint64_t next_attempt_id = 0U;
  std::optional<AgentProvider> reviewer_provider = std::nullopt;
};

[[nodiscard]] std::optional<AgentProvider> resolve_coding_reviewer_provider(
    Discussion const& discussion) noexcept;

[[nodiscard]] std::vector<ReviewFindingSummary> compute_review_finding_summaries(
    CodingReviewCheckpoint const& checkpoint);

[[nodiscard]] bool has_controversial_review_finding(CodingReviewCheckpoint const& checkpoint);

[[nodiscard]] CodingReviewStartResult start_coding_review_checkpoint(Discussion& discussion,
                                                                     DiscussionTimestamp now);

[[nodiscard]] CodingReviewStartResult advance_coding_review_pass_on_stop(Discussion& discussion,
                                                                         DiscussionTimestamp now);

[[nodiscard]] bool apply_coding_review_pass_result(Discussion& discussion,
                                                   CodingReviewPassCommitInput const& input,
                                                   DiscussionTimestamp now);

[[nodiscard]] bool apply_coding_review_pass_failure(Discussion& discussion,
                                                    CodingReviewPassFailureInput const& input,
                                                    DiscussionTimestamp now);

[[nodiscard]] bool cancel_active_coding_review_pass(Discussion& discussion,
                                                    DiscussionTimestamp now);

[[nodiscard]] CodingReviewDeliveryResult record_review_findings_delivered(
    Discussion& discussion, CheckpointId const& checkpoint_id, std::uint32_t pass_number,
    SnapshotFingerprint const& current_fingerprint, DiscussionTimestamp now);

[[nodiscard]] bool mark_review_checkpoint_stale(Discussion& discussion,
                                                CheckpointId const& checkpoint_id,
                                                std::uint32_t pass_number, std::string reason,
                                                DiscussionTimestamp now);

[[nodiscard]] ImplementerReviewReplyOutcome apply_implementer_review_reply(
    Discussion& discussion, ImplementerReviewReplyInput const& input, DiscussionTimestamp now);

[[nodiscard]] bool handle_implementer_stop_hook(
    Discussion& discussion, AgentSessionId const& session_id,
    std::optional<SnapshotFingerprint> const& current_fingerprint, DiscussionTimestamp now);

[[nodiscard]] std::string format_review_delivery_payload(Discussion const& discussion,
                                                         CodingReviewCheckpoint const& checkpoint);

[[nodiscard]] std::optional<std::string> validate_coding_review_turn_payload(
    ParsedDiscussionTurnPayload const& payload);

}  // namespace moe::parent
