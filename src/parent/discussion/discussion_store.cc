#include "src/parent/discussion/discussion_store.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/base/private_temp_file.h"
#include "src/base/sha256.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_store.pb.h"

namespace moe::parent {
namespace {

constexpr char const* STATE_DIRECTORY_ENVIRONMENT = "MOE_STATE_DIRECTORY";
constexpr char const* STORE_FILENAME = "discussions.pb";
constexpr mode_t STORE_FILE_MODE = 0600;

[[noreturn]] void throw_errno(std::string const& operation) {
  int const error = errno;
  throw std::system_error(error, std::generic_category(), operation);
}

bool has_non_empty_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

void write_all_bytes(base::FileDescriptor const descriptor, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(descriptor.value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw_errno("write discussion store");
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

void best_effort_sync_directory(std::filesystem::path const& directory) noexcept {
  int const fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return;
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
  static_cast<void>(::fsync(owned.get().value()));
}

discussion_persistence::DiscussionProviderProto to_proto(AgentProvider const provider) {
  switch (provider) {
    case AgentProvider::CODEX:
      return discussion_persistence::DISCUSSION_PROVIDER_CODEX;
    case AgentProvider::CLAUDE_CODE:
      return discussion_persistence::DISCUSSION_PROVIDER_CLAUDE_CODE;
    case AgentProvider::ANTIGRAVITY:
      return discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY;
  }
  throw std::logic_error("unknown agent provider");
}

AgentProvider from_proto(discussion_persistence::DiscussionProviderProto const provider) {
  switch (provider) {
    case discussion_persistence::DISCUSSION_PROVIDER_CODEX:
      return AgentProvider::CODEX;
    case discussion_persistence::DISCUSSION_PROVIDER_CLAUDE_CODE:
      return AgentProvider::CLAUDE_CODE;
    case discussion_persistence::DISCUSSION_PROVIDER_ANTIGRAVITY:
      return AgentProvider::ANTIGRAVITY;
    default:
      throw std::invalid_argument("invalid persisted discussion provider");
  }
}

std::optional<AgentProvider> from_optional_provider(
    discussion_persistence::DiscussionProviderProto const provider) {
  if (provider == discussion_persistence::DISCUSSION_PROVIDER_UNSPECIFIED) {
    return std::nullopt;
  }
  return from_proto(provider);
}

discussion_persistence::DiscussionStateProto to_proto(AgentSessionState const state) {
  switch (state) {
    case AgentSessionState::NEEDS_ACTION:
      return discussion_persistence::DISCUSSION_STATE_NEEDS_ACTION;
    case AgentSessionState::UNREAD_FINISHED:
      return discussion_persistence::DISCUSSION_STATE_UNREAD_FINISHED;
    case AgentSessionState::WORKING:
      return discussion_persistence::DISCUSSION_STATE_WORKING;
    case AgentSessionState::SEEN_IDLE:
      return discussion_persistence::DISCUSSION_STATE_SEEN_IDLE;
    case AgentSessionState::CLOSED:
      return discussion_persistence::DISCUSSION_STATE_CLOSED;
    case AgentSessionState::ARCHIVED:
      return discussion_persistence::DISCUSSION_STATE_ARCHIVED;
  }
  throw std::logic_error("unknown discussion state");
}

AgentSessionState from_proto(discussion_persistence::DiscussionStateProto const state) {
  switch (state) {
    case discussion_persistence::DISCUSSION_STATE_NEEDS_ACTION:
      return AgentSessionState::NEEDS_ACTION;
    case discussion_persistence::DISCUSSION_STATE_UNREAD_FINISHED:
      return AgentSessionState::UNREAD_FINISHED;
    case discussion_persistence::DISCUSSION_STATE_WORKING:
      return AgentSessionState::WORKING;
    case discussion_persistence::DISCUSSION_STATE_SEEN_IDLE:
      return AgentSessionState::SEEN_IDLE;
    case discussion_persistence::DISCUSSION_STATE_CLOSED:
      return AgentSessionState::CLOSED;
    case discussion_persistence::DISCUSSION_STATE_ARCHIVED:
      return AgentSessionState::ARCHIVED;
    default:
      throw std::invalid_argument("invalid persisted discussion state");
  }
}

discussion_persistence::DiscussionTurnVerdictProto to_proto(DiscussionTurnVerdict const verdict) {
  switch (verdict) {
    case DiscussionTurnVerdict::PROPOSAL:
      return discussion_persistence::DISCUSSION_TURN_VERDICT_PROPOSAL;
    case DiscussionTurnVerdict::AGREED:
      return discussion_persistence::DISCUSSION_TURN_VERDICT_AGREED;
    case DiscussionTurnVerdict::PUSHBACK:
      return discussion_persistence::DISCUSSION_TURN_VERDICT_PUSHBACK;
  }
  throw std::logic_error("unknown discussion turn verdict");
}

DiscussionTurnVerdict from_proto(discussion_persistence::DiscussionTurnVerdictProto const verdict) {
  switch (verdict) {
    case discussion_persistence::DISCUSSION_TURN_VERDICT_PROPOSAL:
      return DiscussionTurnVerdict::PROPOSAL;
    case discussion_persistence::DISCUSSION_TURN_VERDICT_AGREED:
      return DiscussionTurnVerdict::AGREED;
    case discussion_persistence::DISCUSSION_TURN_VERDICT_PUSHBACK:
      return DiscussionTurnVerdict::PUSHBACK;
    default:
      throw std::invalid_argument("invalid persisted discussion verdict");
  }
}

discussion_persistence::DiscussionModeProto to_proto(DiscussionMode const mode) {
  switch (mode) {
    case DiscussionMode::ITERATIVE:
      return discussion_persistence::DISCUSSION_MODE_ITERATIVE;
    case DiscussionMode::SYNTHESIS:
      return discussion_persistence::DISCUSSION_MODE_SYNTHESIS;
  }
  throw std::logic_error("unknown discussion mode");
}

DiscussionMode from_proto(discussion_persistence::DiscussionModeProto const mode) {
  switch (mode) {
    case discussion_persistence::DISCUSSION_MODE_UNSPECIFIED:
    case discussion_persistence::DISCUSSION_MODE_ITERATIVE:
      return DiscussionMode::ITERATIVE;
    case discussion_persistence::DISCUSSION_MODE_SYNTHESIS:
      return DiscussionMode::SYNTHESIS;
    default:
      throw std::invalid_argument("invalid persisted discussion mode");
  }
}

discussion_persistence::DiscussionTurnRoleProto to_proto(DiscussionTurnRole const role) {
  switch (role) {
    case DiscussionTurnRole::PROPOSER:
      return discussion_persistence::DISCUSSION_TURN_ROLE_PROPOSER;
    case DiscussionTurnRole::REVIEWER:
      return discussion_persistence::DISCUSSION_TURN_ROLE_REVIEWER;
    case DiscussionTurnRole::CONTRIBUTOR:
      return discussion_persistence::DISCUSSION_TURN_ROLE_CONTRIBUTOR;
    case DiscussionTurnRole::SYNTHESIZER:
      return discussion_persistence::DISCUSSION_TURN_ROLE_SYNTHESIZER;
  }
  throw std::logic_error("unknown discussion turn role");
}

DiscussionTurnRole from_proto(discussion_persistence::DiscussionTurnRoleProto const role) {
  switch (role) {
    case discussion_persistence::DISCUSSION_TURN_ROLE_PROPOSER:
      return DiscussionTurnRole::PROPOSER;
    case discussion_persistence::DISCUSSION_TURN_ROLE_REVIEWER:
      return DiscussionTurnRole::REVIEWER;
    case discussion_persistence::DISCUSSION_TURN_ROLE_CONTRIBUTOR:
      return DiscussionTurnRole::CONTRIBUTOR;
    case discussion_persistence::DISCUSSION_TURN_ROLE_SYNTHESIZER:
      return DiscussionTurnRole::SYNTHESIZER;
    default:
      throw std::invalid_argument("invalid persisted discussion role");
  }
}

std::optional<DiscussionTurnRole> from_optional_role(
    discussion_persistence::DiscussionTurnRoleProto const role) {
  if (role == discussion_persistence::DISCUSSION_TURN_ROLE_UNSPECIFIED) {
    return std::nullopt;
  }
  return from_proto(role);
}

discussion_persistence::DiscussionHardBlockKindProto to_proto(DiscussionHardBlockKind const kind) {
  switch (kind) {
    case DiscussionHardBlockKind::USER_DECISION:
      return discussion_persistence::DISCUSSION_HARD_BLOCK_KIND_USER_DECISION;
    case DiscussionHardBlockKind::OPERATIONAL:
      return discussion_persistence::DISCUSSION_HARD_BLOCK_KIND_OPERATIONAL;
  }
  throw std::logic_error("unknown discussion hard block kind");
}

DiscussionHardBlockKind from_proto(
    discussion_persistence::DiscussionHardBlockKindProto const kind) {
  switch (kind) {
    case discussion_persistence::DISCUSSION_HARD_BLOCK_KIND_UNSPECIFIED:
    case discussion_persistence::DISCUSSION_HARD_BLOCK_KIND_USER_DECISION:
      return DiscussionHardBlockKind::USER_DECISION;
    case discussion_persistence::DISCUSSION_HARD_BLOCK_KIND_OPERATIONAL:
      return DiscussionHardBlockKind::OPERATIONAL;
    default:
      throw std::invalid_argument("invalid persisted discussion hard block kind");
  }
}

discussion_persistence::DiscussionPointStanceKindProto to_proto(
    DiscussionPointStanceKind const stance) {
  switch (stance) {
    case DiscussionPointStanceKind::SUPPORT:
      return discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT;
    case DiscussionPointStanceKind::DISSENT:
      return discussion_persistence::DISCUSSION_POINT_STANCE_KIND_DISSENT;
  }
  throw std::logic_error("unknown point stance kind");
}

DiscussionPointStanceKind from_proto(
    discussion_persistence::DiscussionPointStanceKindProto const stance) {
  switch (stance) {
    case discussion_persistence::DISCUSSION_POINT_STANCE_KIND_SUPPORT:
      return DiscussionPointStanceKind::SUPPORT;
    case discussion_persistence::DISCUSSION_POINT_STANCE_KIND_DISSENT:
      return DiscussionPointStanceKind::DISSENT;
    default:
      throw std::invalid_argument("invalid persisted point stance kind");
  }
}

discussion_persistence::DiscussionResolutionStatusProto to_proto(
    DiscussionResolutionStatus const status) {
  switch (status) {
    case DiscussionResolutionStatus::IN_PROGRESS:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_IN_PROGRESS;
    case DiscussionResolutionStatus::VERIFIED:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_VERIFIED;
    case DiscussionResolutionStatus::SYNTHESIZED:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_SYNTHESIZED;
    case DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_RECOMMENDATION_WITH_DISSENT;
    case DiscussionResolutionStatus::UNVERIFIED_PENDING:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_UNVERIFIED_PENDING;
    case DiscussionResolutionStatus::NEEDS_USER_DECISION:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_NEEDS_USER_DECISION;
    case DiscussionResolutionStatus::OPERATIONAL_FAILURE:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_OPERATIONAL_FAILURE;
    case DiscussionResolutionStatus::INTERRUPTED:
      return discussion_persistence::DISCUSSION_RESOLUTION_STATUS_INTERRUPTED;
  }
  throw std::logic_error("unknown discussion resolution status");
}

discussion_persistence::ReviewCheckpointStatusProto to_proto(ReviewCheckpointStatus const status) {
  switch (status) {
    case ReviewCheckpointStatus::REVIEWING:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_REVIEWING;
    case ReviewCheckpointStatus::VERIFIED:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_VERIFIED;
    case ReviewCheckpointStatus::FINDINGS_READY:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_FINDINGS_READY;
    case ReviewCheckpointStatus::AWAITING_IMPLEMENTER:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_AWAITING_IMPLEMENTER;
    case ReviewCheckpointStatus::PENDING_VERIFICATION:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_PENDING_VERIFICATION;
    case ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_READY_FOR_MANUAL_RECHECK;
    case ReviewCheckpointStatus::STALE:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_STALE;
    case ReviewCheckpointStatus::NEEDS_USER_ACTION:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_NEEDS_USER_ACTION;
    case ReviewCheckpointStatus::FAILED:
      return discussion_persistence::REVIEW_CHECKPOINT_STATUS_FAILED;
  }
  throw std::logic_error("unknown review checkpoint status");
}

ReviewCheckpointStatus from_proto(
    discussion_persistence::ReviewCheckpointStatusProto const status) {
  switch (status) {
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_REVIEWING:
      return ReviewCheckpointStatus::REVIEWING;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_VERIFIED:
      return ReviewCheckpointStatus::VERIFIED;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_FINDINGS_READY:
      return ReviewCheckpointStatus::FINDINGS_READY;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_AWAITING_IMPLEMENTER:
      return ReviewCheckpointStatus::AWAITING_IMPLEMENTER;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_PENDING_VERIFICATION:
      return ReviewCheckpointStatus::PENDING_VERIFICATION;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_READY_FOR_MANUAL_RECHECK:
      return ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_STALE:
      return ReviewCheckpointStatus::STALE;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_NEEDS_USER_ACTION:
      return ReviewCheckpointStatus::NEEDS_USER_ACTION;
    case discussion_persistence::REVIEW_CHECKPOINT_STATUS_FAILED:
      return ReviewCheckpointStatus::FAILED;
    default:
      throw std::invalid_argument("invalid persisted review checkpoint status");
  }
}

discussion_persistence::ReviewReplyKindProto to_proto(ReviewReplyKind const kind) {
  switch (kind) {
    case ReviewReplyKind::FIXED:
      return discussion_persistence::REVIEW_REPLY_KIND_FIXED;
    case ReviewReplyKind::REBUTTAL:
      return discussion_persistence::REVIEW_REPLY_KIND_REBUTTAL;
    case ReviewReplyKind::NEED_USER:
      return discussion_persistence::REVIEW_REPLY_KIND_NEED_USER;
  }
  throw std::logic_error("unknown review reply kind");
}

ReviewReplyKind from_proto(discussion_persistence::ReviewReplyKindProto const kind) {
  switch (kind) {
    case discussion_persistence::REVIEW_REPLY_KIND_FIXED:
      return ReviewReplyKind::FIXED;
    case discussion_persistence::REVIEW_REPLY_KIND_REBUTTAL:
      return ReviewReplyKind::REBUTTAL;
    case discussion_persistence::REVIEW_REPLY_KIND_NEED_USER:
      return ReviewReplyKind::NEED_USER;
    default:
      throw std::invalid_argument("invalid persisted review reply kind");
  }
}

void write_finding_stance_proto(ReviewFindingStance const& stance,
                                discussion_persistence::ReviewFindingStanceRecord* const out) {
  out->set_finding_id(stance.finding_id);
  out->set_resolution_revision(stance.resolution_revision);
  out->set_provider(to_proto(stance.provider));
  out->set_stance(to_proto(stance.stance));
  out->set_rationale(stance.rationale);
  if (stance.alternative.has_value()) {
    out->set_alternative(*stance.alternative);
  }
  out->set_pass_number(stance.pass_number);
}

ReviewFindingStance read_finding_stance_proto(
    discussion_persistence::ReviewFindingStanceRecord const& rec) {
  return ReviewFindingStance{
      .finding_id = rec.finding_id(),
      .resolution_revision = rec.resolution_revision() == 0U ? 1U : rec.resolution_revision(),
      .provider = from_proto(rec.provider()),
      .stance = from_proto(rec.stance()),
      .rationale = rec.rationale(),
      .alternative =
          rec.alternative().empty() ? std::nullopt : std::optional<std::string>(rec.alternative()),
      .pass_number = rec.pass_number() == 0U ? 1U : rec.pass_number(),
  };
}

void write_checkpoint_proto(CodingReviewCheckpoint const& chk,
                            discussion_persistence::CodingReviewCheckpointRecord* const out) {
  out->set_id(chk.id.value());
  out->set_pass_number(chk.pass_number);
  out->set_burst_turns_completed(chk.burst_turns_completed);
  out->set_unchanged_pushback_streak(chk.unchanged_pushback_streak);
  out->set_implementer_session_id(chk.implementer_session_id.value());
  out->set_implementer_provider(to_proto(chk.implementer_provider));
  out->set_reviewer_provider(to_proto(chk.reviewer_provider));
  out->set_status(to_proto(chk.status));
  if (chk.snapshot_fingerprint.has_value()) {
    out->set_snapshot_fingerprint(chk.snapshot_fingerprint->value());
  }
  out->set_base_commit(chk.base_commit);
  out->set_head_commit(chk.head_commit);
  out->set_snapshot_incomplete(chk.snapshot_incomplete);
  for (std::string const& reason : chk.incomplete_reasons) {
    out->add_incomplete_reasons(reason);
  }
  if (chk.status_notice.has_value()) {
    out->set_status_notice(*chk.status_notice);
  }
  out->set_reviewer_summary(chk.reviewer_summary);
  for (std::string const& ref : chk.reviewer_refs) {
    out->add_reviewer_refs(ref);
  }
  for (ReviewFinding const& f : chk.findings) {
    discussion_persistence::ReviewFindingRecord* const out_f = out->add_findings();
    out_f->set_finding_id(f.finding_id);
    out_f->set_resolution_revision(f.resolution_revision);
    out_f->set_title(f.title);
    out_f->set_proposed_resolution(f.proposed_resolution);
    for (std::string const& ref : f.refs) {
      out_f->add_refs(ref);
    }
  }
  for (ReviewFindingStance const& st : chk.finding_stances) {
    write_finding_stance_proto(st, out->add_finding_stances());
  }
  for (ImplementerReviewReply const& reply : chk.implementer_replies) {
    discussion_persistence::ImplementerReviewReplyRecord* const out_r =
        out->add_implementer_replies();
    out_r->set_pass_number(reply.pass_number);
    out_r->set_kind(to_proto(reply.kind));
    out_r->set_summary(reply.summary);
    for (ReviewFindingStance const& st : reply.finding_stances) {
      write_finding_stance_proto(st, out_r->add_finding_stances());
    }
    for (std::string const& ref : reply.refs) {
      out_r->add_refs(ref);
    }
    for (std::string const& test_entry : reply.tests_run) {
      out_r->add_tests_run(test_entry);
    }
    out_r->set_created_at_ms(reply.created_at.milliseconds_since_epoch());
  }
  out->set_delivered_pass_number(chk.delivered_pass_number);
  out->set_last_replied_pass_number(chk.last_replied_pass_number);
  out->set_stop_seen_for_pass(chk.stop_seen_for_pass);
  out->set_active_attempt_id(chk.active_attempt_id);
  out->set_created_at_ms(chk.created_at.milliseconds_since_epoch());
  out->set_updated_at_ms(chk.updated_at.milliseconds_since_epoch());
}

CodingReviewCheckpoint read_checkpoint_proto(
    discussion_persistence::CodingReviewCheckpointRecord const& rec) {
  if (rec.id().empty() || !is_valid_discussion_identifier(rec.id())) {
    throw std::invalid_argument("invalid persisted review checkpoint id");
  }
  if (rec.implementer_session_id().empty()) {
    throw std::invalid_argument("persisted review checkpoint missing implementer_session_id");
  }
  CodingReviewCheckpoint chk{
      .id = CheckpointId(rec.id()),
      .pass_number = rec.pass_number() == 0U ? 1U : rec.pass_number(),
      .burst_turns_completed = rec.burst_turns_completed(),
      .unchanged_pushback_streak = rec.unchanged_pushback_streak(),
      .implementer_session_id = AgentSessionId(rec.implementer_session_id()),
      .implementer_provider = from_proto(rec.implementer_provider()),
      .reviewer_provider = from_proto(rec.reviewer_provider()),
      .status = from_proto(rec.status()),
      .snapshot_fingerprint =
          rec.snapshot_fingerprint().empty()
              ? std::nullopt
              : std::optional<SnapshotFingerprint>(SnapshotFingerprint(rec.snapshot_fingerprint())),
      .base_commit = rec.base_commit(),
      .head_commit = rec.head_commit(),
      .snapshot_incomplete = rec.snapshot_incomplete(),
      .incomplete_reasons = {},
      .status_notice = rec.status_notice().empty()
                           ? std::nullopt
                           : std::optional<std::string>(rec.status_notice()),
      .reviewer_summary = rec.reviewer_summary(),
      .reviewer_refs = {},
      .findings = {},
      .finding_stances = {},
      .implementer_replies = {},
      .delivered_pass_number = rec.delivered_pass_number(),
      .last_replied_pass_number = rec.last_replied_pass_number(),
      .stop_seen_for_pass = rec.stop_seen_for_pass(),
      .active_attempt_id = rec.active_attempt_id(),
      .created_at = DiscussionTimestamp(rec.created_at_ms()),
      .updated_at = DiscussionTimestamp(rec.updated_at_ms()),
  };
  for (std::string const& reason : rec.incomplete_reasons()) {
    chk.incomplete_reasons.push_back(reason);
  }
  for (std::string const& ref : rec.reviewer_refs()) {
    chk.reviewer_refs.push_back(ref);
  }
  for (discussion_persistence::ReviewFindingRecord const& f : rec.findings()) {
    ReviewFinding finding{
        .finding_id = f.finding_id(),
        .resolution_revision = f.resolution_revision() == 0U ? 1U : f.resolution_revision(),
        .title = f.title(),
        .proposed_resolution = f.proposed_resolution(),
        .refs = {},
    };
    for (std::string const& ref : f.refs()) {
      finding.refs.push_back(ref);
    }
    chk.findings.push_back(std::move(finding));
  }
  for (discussion_persistence::ReviewFindingStanceRecord const& st : rec.finding_stances()) {
    chk.finding_stances.push_back(read_finding_stance_proto(st));
  }
  for (discussion_persistence::ImplementerReviewReplyRecord const& r : rec.implementer_replies()) {
    ImplementerReviewReply reply{
        .pass_number = r.pass_number() == 0U ? 1U : r.pass_number(),
        .kind = from_proto(r.kind()),
        .summary = r.summary(),
        .finding_stances = {},
        .refs = {},
        .tests_run = {},
        .created_at = DiscussionTimestamp(r.created_at_ms()),
    };
    for (discussion_persistence::ReviewFindingStanceRecord const& st : r.finding_stances()) {
      reply.finding_stances.push_back(read_finding_stance_proto(st));
    }
    for (std::string const& ref : r.refs()) {
      reply.refs.push_back(ref);
    }
    for (std::string const& test_entry : r.tests_run()) {
      reply.tests_run.push_back(test_entry);
    }
    chk.implementer_replies.push_back(std::move(reply));
  }
  return chk;
}

DiscussionResolutionStatus from_proto(
    discussion_persistence::DiscussionResolutionStatusProto const status) {
  switch (status) {
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_IN_PROGRESS:
      return DiscussionResolutionStatus::IN_PROGRESS;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_VERIFIED:
      return DiscussionResolutionStatus::VERIFIED;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_SYNTHESIZED:
      return DiscussionResolutionStatus::SYNTHESIZED;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_RECOMMENDATION_WITH_DISSENT:
      return DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_UNVERIFIED_PENDING:
      return DiscussionResolutionStatus::UNVERIFIED_PENDING;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_NEEDS_USER_DECISION:
      return DiscussionResolutionStatus::NEEDS_USER_DECISION;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_OPERATIONAL_FAILURE:
      return DiscussionResolutionStatus::OPERATIONAL_FAILURE;
    case discussion_persistence::DISCUSSION_RESOLUTION_STATUS_INTERRUPTED:
      return DiscussionResolutionStatus::INTERRUPTED;
    default:
      throw std::invalid_argument("invalid persisted discussion resolution status");
  }
}

discussion_persistence::DiscussionNeedsActionReasonProto to_proto(
    std::optional<DiscussionNeedsActionReason> const reason) {
  if (!reason.has_value()) {
    return discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_UNSPECIFIED;
  }
  switch (*reason) {
    case DiscussionNeedsActionReason::BATCHED_USER_DECISION:
      return discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BATCHED_USER_DECISION;
    case DiscussionNeedsActionReason::HARD_BLOCKED:
      return discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_HARD_BLOCKED;
    case DiscussionNeedsActionReason::OPERATIONAL_FAILURE:
      return discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_OPERATIONAL_FAILURE;
    case DiscussionNeedsActionReason::INTERRUPTED:
      return discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_INTERRUPTED;
    case DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL:
      return discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BLOCKING_TOOL_DENIAL;
  }
  throw std::logic_error("unknown discussion needs action reason");
}

std::optional<DiscussionNeedsActionReason> from_proto(
    discussion_persistence::DiscussionNeedsActionReasonProto const reason) {
  switch (reason) {
    case discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_UNSPECIFIED:
      return std::nullopt;
    case discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BATCHED_USER_DECISION:
      return DiscussionNeedsActionReason::BATCHED_USER_DECISION;
    case discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_HARD_BLOCKED:
      return DiscussionNeedsActionReason::HARD_BLOCKED;
    case discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_OPERATIONAL_FAILURE:
      return DiscussionNeedsActionReason::OPERATIONAL_FAILURE;
    case discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_INTERRUPTED:
      return DiscussionNeedsActionReason::INTERRUPTED;
    case discussion_persistence::DISCUSSION_NEEDS_ACTION_REASON_BLOCKING_TOOL_DENIAL:
      return DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL;
    default:
      throw std::invalid_argument("invalid persisted discussion needs action reason");
  }
}

void write_point_proto(DiscussionDecisionPoint const& point,
                       discussion_persistence::DiscussionDecisionPointRecord* const out) {
  out->set_id(point.id.value());
  out->set_revision(point.revision);
  out->set_title(point.title);
  out->set_recommendation(point.recommendation);
  if (point.raised_by.has_value()) {
    out->set_raised_by(to_proto(*point.raised_by));
  }
  out->set_outside_signed_off_brief(point.outside_signed_off_brief);
}

// R5-H7 + R6-H6 + R7-H4: Collision-safe deterministic migration for previously valid >128-byte OR
// control-char-containing historical identifiers on store load. Pass 1 reserves all unchanged valid
// identifiers so a migrated identifier NEVER aliases an existing valid identifier or triggers
// duplicate-point quarantine; Pass 2 resolves any collision deterministically and maps every
// reference to the same historical identifier consistently.
class LegacyIdentifierMapper {
 public:
  void reserve_if_valid(std::string_view const raw) {
    if (is_valid_id(raw)) {
      reserved.emplace(raw);
    }
  }

  std::string normalize(std::string_view const raw, char const* const label) {
    if (raw.empty()) {
      throw std::invalid_argument(std::string(label) + " must be non-empty");
    }
    if (is_valid_id(raw)) {
      reserved.emplace(raw);
      return std::string(raw);
    }
    std::string const key(raw);
    if (auto const found = migrated.find(key); found != migrated.end()) {
      return found->second;
    }

    constexpr std::size_t MAX_ID_LEN = 128U;
    constexpr std::size_t HASH_SUFFIX_LEN = 16U;
    constexpr std::size_t MAX_PREFIX_LEN = MAX_ID_LEN - HASH_SUFFIX_LEN - 1U;
    std::string sanitized_prefix;
    sanitized_prefix.reserve(std::min(raw.size(), MAX_PREFIX_LEN));
    for (char const ch : raw) {
      auto const byte = static_cast<unsigned char>(ch);
      if (byte < 0x20U || byte == 0x7fU) {
        continue;
      }
      if (sanitized_prefix.size() >= MAX_PREFIX_LEN) {
        break;
      }
      sanitized_prefix.push_back(ch);
    }
    std::size_t prefix_len = sanitized_prefix.size();
    while (prefix_len > 0U &&
           (static_cast<unsigned char>(sanitized_prefix[prefix_len - 1U]) & 0xC0U) == 0x80U) {
      --prefix_len;
    }
    if (prefix_len > 0U &&
        (static_cast<unsigned char>(sanitized_prefix[prefix_len - 1U]) & 0x80U) != 0U) {
      --prefix_len;
    }
    sanitized_prefix.resize(prefix_len);

    std::string candidate;
    for (std::uint64_t attempt = 0U;; ++attempt) {
      std::string digest_input(raw);
      if (attempt > 0U) {
        digest_input.push_back('\0');
        digest_input.append("collision");
        digest_input.push_back('\0');
        digest_input.append(std::to_string(attempt));
      }
      std::string const digest = base::sha256_hex(digest_input);
      candidate.clear();
      candidate.reserve(sanitized_prefix.size() + 3U + HASH_SUFFIX_LEN);
      if (!sanitized_prefix.empty()) {
        candidate.append(sanitized_prefix);
        candidate.push_back('_');
      } else {
        candidate.append("id_");
      }
      candidate.append(digest.data(), HASH_SUFFIX_LEN);
      if (!reserved.contains(candidate)) {
        break;
      }
    }
    reserved.insert(candidate);
    migrated.emplace(key, candidate);
    return candidate;
  }

 private:
  static bool is_valid_id(std::string_view const raw) noexcept {
    constexpr std::size_t MAX_ID_LEN = 128U;
    if (raw.empty() || raw.size() > MAX_ID_LEN) {
      return false;
    }
    return std::ranges::all_of(raw, [](char const ch) noexcept {
      auto const byte = static_cast<unsigned char>(ch);
      return byte >= 0x20U && byte != 0x7fU;
    });
  }

  std::unordered_set<std::string> reserved;
  std::unordered_map<std::string, std::string> migrated;
};

DiscussionDecisionPoint read_point_proto(
    discussion_persistence::DiscussionDecisionPointRecord const& record,
    LegacyIdentifierMapper& point_id_mapper) {
  return DiscussionDecisionPoint{
      .id = DecisionPointId(point_id_mapper.normalize(record.id(), "decision point id")),
      .revision = record.revision(),
      .title = record.title(),
      .recommendation = record.recommendation(),
      .raised_by = from_optional_provider(record.raised_by()),
      .outside_signed_off_brief = record.outside_signed_off_brief(),
  };
}

void write_stance_proto(DiscussionPointStance const& stance,
                        discussion_persistence::DiscussionPointStanceRecord* const out) {
  out->set_point_id(stance.point_id.value());
  out->set_revision(stance.revision);
  out->set_brief_revision(stance.brief_revision);
  out->set_provider(to_proto(stance.provider));
  out->set_stance(to_proto(stance.stance));
  out->set_rationale(stance.rationale);
  if (stance.alternative.has_value()) {
    out->set_alternative(*stance.alternative);
  }
  out->set_turn_number(stance.turn_number);
}

DiscussionPointStance read_stance_proto(
    discussion_persistence::DiscussionPointStanceRecord const& record,
    LegacyIdentifierMapper& point_id_mapper) {
  return DiscussionPointStance{
      .point_id =
          DecisionPointId(point_id_mapper.normalize(record.point_id(), "decision point id")),
      .revision = record.revision(),
      .brief_revision = record.brief_revision(),
      .provider = from_proto(record.provider()),
      .stance = from_proto(record.stance()),
      .rationale = record.rationale(),
      .alternative = record.alternative().empty()
                         ? std::nullopt
                         : std::optional<std::string>(record.alternative()),
      .turn_number = record.turn_number(),
  };
}

void write_trail_proto(DiscussionTrailItem const& item,
                       discussion_persistence::DiscussionTrailItemRecord* const out) {
  out->set_title(item.title);
  out->set_attribution(item.attribution);
  out->set_summary(item.summary);
  for (std::uint32_t const src : item.source_turns) {
    out->add_source_turns(src);
  }
}

DiscussionTrailItem read_trail_proto(
    discussion_persistence::DiscussionTrailItemRecord const& record) {
  DiscussionTrailItem item{
      .title = record.title(),
      .attribution = record.attribution(),
      .summary = record.summary(),
      .source_turns = {},
  };
  item.source_turns.reserve(static_cast<std::size_t>(record.source_turns_size()));
  for (std::uint32_t const src : record.source_turns()) {
    item.source_turns.push_back(src);
  }
  return item;
}

void write_user_decision_proto(DiscussionUserDecision const& decision,
                               discussion_persistence::DiscussionUserDecisionRecord* const out) {
  out->set_id(decision.id);
  out->set_question(decision.question);
  for (std::string const& opt : decision.options) {
    out->add_options(opt);
  }
  out->set_recommendation(decision.recommendation);
  out->set_raised_at_nudge_sequence(decision.raised_at_nudge_sequence);
}

DiscussionUserDecision read_user_decision_proto(
    discussion_persistence::DiscussionUserDecisionRecord const& record,
    LegacyIdentifierMapper& decision_id_mapper) {
  DiscussionUserDecision decision{
      .id = record.id().empty() ? std::string{}
                                : decision_id_mapper.normalize(record.id(), "user decision id"),
      .question = record.question(),
      .options = {},
      .recommendation = record.recommendation(),
      .raised_at_nudge_sequence = record.raised_at_nudge_sequence(),
  };
  decision.options.reserve(static_cast<std::size_t>(record.options_size()));
  for (std::string const& opt : record.options()) {
    decision.options.push_back(opt);
  }
  return decision;
}

std::optional<std::string> optional_string(std::string const& value) {
  return value.empty() ? std::nullopt : std::optional<std::string>(value);
}

bool discussion_requires_v3_format(Discussion const& discussion) noexcept {
  if (discussion.mode != DiscussionMode::ITERATIVE || discussion.manager_provider.has_value() ||
      discussion.resolution_status == DiscussionResolutionStatus::SYNTHESIZED ||
      discussion.active_turns.size() > 1U || discussion.autopilot_enabled ||
      discussion.autopilot_implementer_provider.has_value() ||
      discussion.autopilot_handoff_attempted_revision != 0U) {
    return true;
  }
  for (DiscussionActiveTurn const& active : discussion.active_turns) {
    if (active.role == DiscussionTurnRole::CONTRIBUTOR ||
        active.role == DiscussionTurnRole::SYNTHESIZER) {
      return true;
    }
  }
  return std::ranges::any_of(discussion.turns, [](DiscussionTurn const& turn) {
    return turn.role == DiscussionTurnRole::CONTRIBUTOR ||
           turn.role == DiscussionTurnRole::SYNTHESIZER;
  });
}

void validate_v2_record_restrictions(discussion_persistence::DiscussionRecord const& entry) {
  if (entry.mode() != discussion_persistence::DISCUSSION_MODE_UNSPECIFIED) {
    throw std::invalid_argument("format v2 discussion record must not contain v3 mode field");
  }
  if (entry.manager_provider() != discussion_persistence::DISCUSSION_PROVIDER_UNSPECIFIED) {
    throw std::invalid_argument(
        "format v2 discussion record must not contain v3 manager_provider field");
  }
  if (entry.active_turns_size() > 0) {
    throw std::invalid_argument(
        "format v2 discussion record must not contain v3 active_turns field");
  }
  if (entry.autopilot_enabled() ||
      entry.autopilot_implementer_provider() !=
          discussion_persistence::DISCUSSION_PROVIDER_UNSPECIFIED ||
      entry.autopilot_handoff_attempted_revision() != 0U) {
    throw std::invalid_argument("format v2 discussion record must not contain v3 autopilot fields");
  }
  if (entry.resolution_status() ==
      discussion_persistence::DISCUSSION_RESOLUTION_STATUS_SYNTHESIZED) {
    throw std::invalid_argument(
        "format v2 discussion record must not contain v3 SYNTHESIZED status");
  }
  if (entry.active_turn_role() == discussion_persistence::DISCUSSION_TURN_ROLE_CONTRIBUTOR ||
      entry.active_turn_role() == discussion_persistence::DISCUSSION_TURN_ROLE_SYNTHESIZER) {
    throw std::invalid_argument(
        "format v2 discussion record must not contain v3 synthesis active turn role");
  }
  for (discussion_persistence::DiscussionTurnRecord const& tr : entry.turns()) {
    if (tr.role() == discussion_persistence::DISCUSSION_TURN_ROLE_CONTRIBUTOR ||
        tr.role() == discussion_persistence::DISCUSSION_TURN_ROLE_SYNTHESIZER) {
      throw std::invalid_argument(
          "format v2 discussion record must not contain v3 synthesis turn role");
    }
  }
}

void validate_loaded_discussion(Discussion const& discussion,
                                std::set<std::string>& seen_discussion_ids) {
  if (!seen_discussion_ids.insert(discussion.id.value()).second) {
    throw std::invalid_argument("duplicate persisted discussion id: " + discussion.id.value());
  }
  if (base::trim_ascii_whitespace(discussion.topic).empty()) {
    throw std::invalid_argument("persisted discussion topic must not be empty");
  }
  if (discussion.location.workspace_path.empty() ||
      !discussion.location.workspace_path.is_absolute()) {
    throw std::invalid_argument("persisted discussion workspace path must be absolute");
  }
  if (std::optional<std::string> const config_error = validate_discussion_mode_config(
          discussion.mode, discussion.manager_provider, discussion.participants);
      config_error.has_value()) {
    throw std::invalid_argument("persisted discussion invalid mode configuration: " +
                                *config_error);
  }
  if (discussion.autopilot_implementer_provider.has_value()) {
    std::vector<AgentProvider> const eligible = discussion_eligible_providers(discussion);
    if (std::ranges::find(eligible, *discussion.autopilot_implementer_provider) == eligible.end()) {
      throw std::invalid_argument(
          "persisted discussion autopilot_implementer_provider is not an eligible provider");
    }
  }
  if (discussion.burst_number == 0U) {
    throw std::invalid_argument("persisted discussion burst_number must be >= 1");
  }
  std::uint32_t const max_burst_turns =
      discussion.mode == DiscussionMode::SYNTHESIS
          ? std::max<std::uint32_t>(MAX_DISCUSSION_TURNS_PER_BURST,
                                    static_cast<std::uint32_t>(discussion.participants.size() + 1U))
          : MAX_DISCUSSION_TURNS_PER_BURST;
  if (discussion.burst_turns_completed > max_burst_turns) {
    throw std::invalid_argument("persisted discussion burst_turns_completed exceeds ceiling");
  }
  if (discussion.next_attempt_id == 0U) {
    throw std::invalid_argument("persisted discussion has invalid attempt_id counters");
  }
  if (discussion.mode == DiscussionMode::ITERATIVE && discussion.active_turns.size() > 1U) {
    throw std::invalid_argument("persisted iterative discussion must not have parallel turns");
  }
  std::set<std::uint64_t> seen_active_attempt_ids;
  for (DiscussionActiveTurn const& active : discussion.active_turns) {
    if (active.attempt_id == 0U || active.attempt_id >= discussion.next_attempt_id) {
      throw std::invalid_argument("persisted discussion has invalid attempt_id counters");
    }
    if (!seen_active_attempt_ids.insert(active.attempt_id).second) {
      throw std::invalid_argument("persisted discussion has duplicate active attempt_id");
    }
    if (discussion.mode == DiscussionMode::ITERATIVE &&
        (active.role == DiscussionTurnRole::CONTRIBUTOR ||
         active.role == DiscussionTurnRole::SYNTHESIZER)) {
      throw std::invalid_argument("persisted iterative discussion has synthesis active turn role");
    }
    if (discussion.mode == DiscussionMode::SYNTHESIS &&
        active.role == DiscussionTurnRole::PROPOSER) {
      throw std::invalid_argument("persisted synthesis discussion has PROPOSER active turn role");
    }
  }
  if (!discussion.active_turns.empty() && discussion.state != AgentSessionState::WORKING) {
    throw std::invalid_argument("persisted discussion has active attempt while not WORKING");
  }
  std::set<std::string> seen_point_ids;
  for (DiscussionDecisionPoint const& point : discussion.current_points) {
    if (!seen_point_ids.insert(point.id.value()).second) {
      throw std::invalid_argument("persisted discussion has duplicate point_id: " +
                                  point.id.value());
    }
    if (point.revision == 0U) {
      throw std::invalid_argument("persisted discussion point has revision 0: " + point.id.value());
    }
  }
  for (std::size_t idx = 0U; idx < discussion.turns.size(); ++idx) {
    DiscussionTurn const& turn = discussion.turns[idx];
    if (turn.turn_number != static_cast<std::uint32_t>(idx + 1U)) {
      throw std::invalid_argument("persisted discussion has non-sequential turn numbers");
    }
    if (discussion.mode == DiscussionMode::ITERATIVE &&
        (turn.role == DiscussionTurnRole::CONTRIBUTOR ||
         turn.role == DiscussionTurnRole::SYNTHESIZER)) {
      throw std::invalid_argument("persisted iterative discussion has synthesis turn role");
    }
    if (discussion.mode == DiscussionMode::SYNTHESIS &&
        (turn.role == DiscussionTurnRole::PROPOSER || turn.role == DiscussionTurnRole::REVIEWER)) {
      throw std::invalid_argument("persisted synthesis discussion has iterative turn role");
    }
  }
  if (discussion.resolution_status == DiscussionResolutionStatus::VERIFIED &&
      !is_brief_fully_verified(discussion)) {
    throw std::invalid_argument(
        "persisted discussion claims VERIFIED without meeting verification invariants");
  }
  if (discussion.resolution_status == DiscussionResolutionStatus::SYNTHESIZED &&
      !is_brief_synthesized(discussion)) {
    throw std::invalid_argument(
        "persisted discussion claims SYNTHESIZED without meeting synthesis invariants");
  }
}

}  // namespace

DiscussionStore::DiscussionStore(std::filesystem::path file_path)
    : store_path(std::move(file_path)) {
  if (store_path.empty() || !store_path.is_absolute() || !store_path.has_filename()) {
    throw std::invalid_argument("discussion store path must be an absolute file path");
  }
}

std::filesystem::path DiscussionStore::default_path() {
  if (char const* const state_dir = std::getenv(STATE_DIRECTORY_ENVIRONMENT);
      has_non_empty_env(state_dir)) {
    std::filesystem::path const state_path(state_dir);
    if (!state_path.is_absolute()) {
      throw std::runtime_error("MOE_STATE_DIRECTORY must be an absolute path");
    }
    return state_path / STORE_FILENAME;
  }
  if (char const* const xdg_state = std::getenv("XDG_STATE_HOME"); has_non_empty_env(xdg_state)) {
    std::filesystem::path const state_home(xdg_state);
    if (!state_home.is_absolute()) {
      throw std::runtime_error("XDG_STATE_HOME must be an absolute path");
    }
    return state_home / "my-opiniated-editor" / STORE_FILENAME;
  }
  if (char const* const home = std::getenv("HOME"); has_non_empty_env(home)) {
    std::filesystem::path const home_path(home);
    if (!home_path.is_absolute()) {
      throw std::runtime_error("HOME must be an absolute path");
    }
    return home_path / ".local" / "state" / "my-opiniated-editor" / STORE_FILENAME;
  }
  throw std::runtime_error(
      "unable to resolve discussion store path: set MOE_STATE_DIRECTORY, XDG_STATE_HOME, or HOME");
}

DiscussionStoreSnapshot DiscussionStore::load_snapshot() const {
  std::error_code error;
  if (!std::filesystem::exists(store_path, error)) {
    if (error != std::error_code{}) {
      throw std::filesystem::filesystem_error("check discussion store existence", store_path,
                                              error);
    }
    return {};
  }

  std::ifstream input(store_path, std::ios::binary);
  if (!input.is_open()) {
    throw std::runtime_error("failed to open discussion store: " + store_path.string());
  }
  std::string const bytes((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
  if (input.bad()) {
    throw std::runtime_error("failed to read discussion store: " + store_path.string());
  }

  discussion_persistence::DiscussionStoreRecord record;
  if (!record.ParseFromString(bytes)) {
    throw DiscussionStoreCorruptError("failed to parse discussion store protobuf");
  }
  if (record.format_version() != FORMAT_VERSION_V2 &&
      record.format_version() != FORMAT_VERSION_V3) {
    throw DiscussionStoreUnsupportedFormatError("unsupported discussion store format version: " +
                                                std::to_string(record.format_version()));
  }
  bool const is_v2_format = record.format_version() == FORMAT_VERSION_V2;

  DiscussionStoreSnapshot snapshot;
  std::vector<Discussion>& discussions = snapshot.discussions;
  discussions.reserve(static_cast<std::size_t>(record.discussions_size()));
  std::set<std::string> seen_discussion_ids;
  LegacyIdentifierMapper discussion_id_mapper;
  for (discussion_persistence::DiscussionRecord const& entry : record.discussions()) {
    discussion_id_mapper.reserve_if_valid(entry.id());
  }
  try {
    for (discussion_persistence::DiscussionRecord const& entry : record.discussions()) {
      if (is_v2_format) {
        validate_v2_record_restrictions(entry);
      }

      // Pass 1 (R7-H4): Reserve all already-valid point IDs and user decision IDs within this
      // discussion before normalizing any historical invalid IDs so migrated outputs can never
      // collide with or alias existing valid identifiers.
      LegacyIdentifierMapper point_id_mapper;
      LegacyIdentifierMapper decision_id_mapper;
      for (discussion_persistence::DiscussionDecisionPointRecord const& pt :
           entry.current_points()) {
        point_id_mapper.reserve_if_valid(pt.id());
      }
      for (discussion_persistence::DiscussionPointStanceRecord const& st :
           entry.current_stances()) {
        point_id_mapper.reserve_if_valid(st.point_id());
      }
      for (discussion_persistence::DiscussionUserDecisionRecord const& dec :
           entry.batched_user_decisions()) {
        decision_id_mapper.reserve_if_valid(dec.id());
      }
      for (discussion_persistence::DiscussionUserNudgeRecord const& nd : entry.nudges()) {
        for (std::string const& answered_id : nd.answered_decision_ids()) {
          decision_id_mapper.reserve_if_valid(answered_id);
        }
      }
      for (discussion_persistence::DiscussionTurnRecord const& tr : entry.turns()) {
        for (discussion_persistence::DiscussionUserDecisionRecord const& dec :
             tr.deferred_user_decisions()) {
          decision_id_mapper.reserve_if_valid(dec.id());
        }
        for (discussion_persistence::DiscussionDecisionPointRecord const& pt : tr.points()) {
          point_id_mapper.reserve_if_valid(pt.id());
        }
        for (discussion_persistence::DiscussionPointStanceRecord const& st : tr.point_stances()) {
          point_id_mapper.reserve_if_valid(st.point_id());
        }
        for (discussion_persistence::DiscussionDecisionPointRecord const& pt : tr.new_points()) {
          point_id_mapper.reserve_if_valid(pt.id());
        }
      }

      DiscussionMode const decoded_mode =
          is_v2_format ? DiscussionMode::ITERATIVE : from_proto(entry.mode());
      std::optional<AgentProvider> const decoded_manager =
          is_v2_format ? std::nullopt : from_optional_provider(entry.manager_provider());

      bool const has_scalar_attempt = entry.active_attempt_id() != 0U;
      std::optional<AgentProvider> const scalar_provider =
          from_optional_provider(entry.active_turn_provider());
      std::optional<DiscussionTurnRole> const scalar_role =
          from_optional_role(entry.active_turn_role());
      if (has_scalar_attempt != scalar_provider.has_value() ||
          has_scalar_attempt != scalar_role.has_value()) {
        throw std::invalid_argument(
            "persisted discussion has inconsistent active-attempt metadata");
      }
      std::optional<DiscussionTimestamp> const scalar_started_at =
          entry.has_active_turn_started_at()
              ? std::optional<DiscussionTimestamp>(
                    DiscussionTimestamp(entry.active_turn_started_at_ms()))
              : std::nullopt;

      std::vector<DiscussionActiveTurn> decoded_active_turns;
      if (!is_v2_format && entry.active_turns_size() > 0) {
        decoded_active_turns.reserve(static_cast<std::size_t>(entry.active_turns_size()));
        for (discussion_persistence::DiscussionActiveTurnRecord const& active_rec :
             entry.active_turns()) {
          decoded_active_turns.push_back(DiscussionActiveTurn{
              .attempt_id = active_rec.attempt_id(),
              .provider = from_proto(active_rec.provider()),
              .role = from_proto(active_rec.role()),
              .started_at = active_rec.has_started_at()
                                ? std::optional<DiscussionTimestamp>(
                                      DiscussionTimestamp(active_rec.started_at_ms()))
                                : std::nullopt,
          });
        }
        if (has_scalar_attempt &&
            (entry.active_attempt_id() != decoded_active_turns[0].attempt_id ||
             *scalar_provider != decoded_active_turns[0].provider ||
             *scalar_role != decoded_active_turns[0].role)) {
          throw std::invalid_argument(
              "persisted discussion scalar active-attempt fields do not match active_turns[0]");
        }
      } else if (has_scalar_attempt) {
        decoded_active_turns.push_back(DiscussionActiveTurn{
            .attempt_id = entry.active_attempt_id(),
            .provider = *scalar_provider,
            .role = *scalar_role,
            .started_at = scalar_started_at,
        });
      }

      Discussion discussion{
          .id = DiscussionId(discussion_id_mapper.normalize(entry.id(), "discussion id")),
          .topic = entry.topic(),
          .location =
              DiscussionLocation{
                  .tray_key = entry.tray_key(),
                  .tray_label = entry.tray_label(),
                  .workspace_path = std::filesystem::path(entry.workspace_path()),
                  .is_git_repository = entry.is_git_repository(),
              },
          .mode = decoded_mode,
          .manager_provider = decoded_manager,
          .participants = {},
          .state = from_proto(entry.state()),
          .resolution_status = from_proto(entry.resolution_status()),
          .needs_action_reason = from_proto(entry.needs_action_reason()),
          .status_detail = optional_string(entry.status_detail()),
          .paused = entry.paused(),
          .burst_in_progress = entry.burst_in_progress(),
          .settled_before_archive = entry.settled_before_archive(),
          .autopilot_enabled = is_v2_format ? false : entry.autopilot_enabled(),
          .autopilot_implementer_provider =
              is_v2_format ? std::nullopt
                           : from_optional_provider(entry.autopilot_implementer_provider()),
          .burst_number = entry.burst_number(),
          .burst_turns_completed = entry.burst_turns_completed(),
          .brief_revision = entry.brief_revision(),
          .brief_nudge_sequence = entry.brief_nudge_sequence(),
          .summary_revision = entry.summary_revision(),
          .last_seen_summary_revision = entry.last_seen_summary_revision(),
          .handoff_summary_revision = entry.handoff_summary_revision(),
          .autopilot_handoff_attempted_revision =
              is_v2_format ? 0U : entry.autopilot_handoff_attempted_revision(),
          .next_attempt_id = entry.next_attempt_id(),
          .active_turns = std::move(decoded_active_turns),
          .bound_implementer_session_id = entry.bound_implementer_session_id().empty()
                                              ? std::nullopt
                                              : std::optional<AgentSessionId>(AgentSessionId(
                                                    entry.bound_implementer_session_id())),
          .bound_implementer_provider = from_optional_provider(entry.bound_implementer_provider()),
          .approved_handoff_prompt = optional_string(entry.approved_handoff_prompt()),
          .ledger_item_id = optional_string(entry.ledger_item_id()),
          .implementer_start_commit = optional_string(entry.implementer_start_commit()),
          .explicit_diff_base = optional_string(entry.explicit_diff_base()),
          .next_checkpoint_sequence =
              entry.next_checkpoint_sequence() == 0U ? 1U : entry.next_checkpoint_sequence(),
          .review_checkpoints = {},
          .current_brief = entry.current_brief(),
          .current_points = {},
          .current_stances = {},
          .current_refs = {},
          .working_assumptions = {},
          .batched_user_decisions = {},
          .curated_trail = {},
          .turns = {},
          .nudges = {},
          .last_failure_diagnostics = entry.last_failure_diagnostics(),
          .state_entered_at = DiscussionTimestamp(entry.state_entered_at_ms()),
          .last_activity_at = DiscussionTimestamp(entry.last_activity_at_ms()),
      };

      for (int const provider_raw : entry.participants()) {
        discussion.participants.push_back(
            from_proto(static_cast<discussion_persistence::DiscussionProviderProto>(provider_raw)));
      }
      for (discussion_persistence::DiscussionDecisionPointRecord const& pt :
           entry.current_points()) {
        discussion.current_points.push_back(read_point_proto(pt, point_id_mapper));
      }
      for (discussion_persistence::DiscussionPointStanceRecord const& st :
           entry.current_stances()) {
        discussion.current_stances.push_back(read_stance_proto(st, point_id_mapper));
      }
      for (std::string const& ref : entry.current_refs()) {
        discussion.current_refs.push_back(ref);
      }
      for (std::string const& assumption : entry.working_assumptions()) {
        discussion.working_assumptions.push_back(assumption);
      }
      for (discussion_persistence::DiscussionUserDecisionRecord const& dec :
           entry.batched_user_decisions()) {
        discussion.batched_user_decisions.push_back(
            read_user_decision_proto(dec, decision_id_mapper));
      }
      for (discussion_persistence::DiscussionTrailItemRecord const& tr : entry.curated_trail()) {
        discussion.curated_trail.push_back(read_trail_proto(tr));
      }
      for (discussion_persistence::CodingReviewCheckpointRecord const& chk :
           entry.review_checkpoints()) {
        discussion.review_checkpoints.push_back(read_checkpoint_proto(chk));
      }
      for (discussion_persistence::DiscussionUserNudgeRecord const& nd : entry.nudges()) {
        DiscussionUserNudge nudge{
            .sequence = nd.sequence(),
            .message = nd.message(),
            .answered_decision_ids = {},
            .created_at = DiscussionTimestamp(nd.created_at_ms()),
            .addressed = nd.addressed(),
        };
        for (std::string const& answered_id : nd.answered_decision_ids()) {
          nudge.answered_decision_ids.push_back(
              answered_id.empty()
                  ? std::string{}
                  : decision_id_mapper.normalize(answered_id, "answered decision id"));
        }
        discussion.nudges.push_back(std::move(nudge));
      }
      for (discussion_persistence::DiscussionTurnRecord const& tr : entry.turns()) {
        DiscussionTurn turn{
            .turn_number = tr.turn_number(),
            .burst_number = tr.burst_number(),
            .provider = from_proto(tr.provider()),
            .role = from_proto(tr.role()),
            .verdict = from_proto(tr.verdict()),
            .hard_blocked = tr.hard_blocked(),
            .hard_block_kind = from_proto(tr.hard_block_kind()),
            .hard_block_reason = optional_string(tr.hard_block_reason()),
            .prose = tr.prose(),
            .brief = optional_string(tr.brief()),
            .disputed_decision = optional_string(tr.disputed_decision()),
            .evidence = optional_string(tr.evidence()),
            .resolution_condition = optional_string(tr.resolution_condition()),
            .refs = {},
            .working_assumptions = {},
            .deferred_user_decisions = {},
            .points = {},
            .point_stances = {},
            .new_points = {},
            .trail = {},
            .stderr_diagnostics = tr.stderr_diagnostics(),
            .tool_denial_detected = tr.tool_denial_detected(),
            .brief_revision = tr.brief_revision(),
            .created_at = DiscussionTimestamp(tr.created_at_ms()),
        };
        for (std::string const& ref : tr.refs()) {
          turn.refs.push_back(ref);
        }
        for (std::string const& assumption : tr.working_assumptions()) {
          turn.working_assumptions.push_back(assumption);
        }
        for (discussion_persistence::DiscussionUserDecisionRecord const& dec :
             tr.deferred_user_decisions()) {
          turn.deferred_user_decisions.push_back(read_user_decision_proto(dec, decision_id_mapper));
        }
        for (discussion_persistence::DiscussionDecisionPointRecord const& pt : tr.points()) {
          turn.points.push_back(read_point_proto(pt, point_id_mapper));
        }
        for (discussion_persistence::DiscussionPointStanceRecord const& st : tr.point_stances()) {
          turn.point_stances.push_back(read_stance_proto(st, point_id_mapper));
        }
        for (discussion_persistence::DiscussionDecisionPointRecord const& pt : tr.new_points()) {
          turn.new_points.push_back(read_point_proto(pt, point_id_mapper));
        }
        for (discussion_persistence::DiscussionTrailItemRecord const& ti : tr.trail()) {
          turn.trail.push_back(read_trail_proto(ti));
        }
        discussion.turns.push_back(std::move(turn));
      }

      validate_loaded_discussion(discussion, seen_discussion_ids);
      discussions.push_back(std::move(discussion));
    }
  } catch (DiscussionStoreUnsupportedFormatError const&) {
    throw;
  } catch (DiscussionStoreCorruptError const&) {
    throw;
  } catch (std::invalid_argument const& error) {
    throw DiscussionStoreCorruptError(error.what());
  }

  std::unordered_set<std::string> seen_priority_entries;
  snapshot.unified_priority_order.reserve(
      static_cast<std::size_t>(record.unified_priority_order_size()));
  for (std::string const& raw_entry : record.unified_priority_order()) {
    constexpr std::string_view DISC_PREFIX = "disc:";
    constexpr std::string_view AGENT_PREFIX = "agent:";
    std::string normalized_entry;
    if (raw_entry.starts_with(DISC_PREFIX)) {
      std::string_view const raw_id = std::string_view(raw_entry).substr(DISC_PREFIX.size());
      if (raw_id.empty()) {
        continue;
      }
      if (is_valid_discussion_identifier(raw_id)) {
        normalized_entry = raw_entry;
      } else {
        try {
          std::string const normalized_id =
              discussion_id_mapper.normalize(raw_id, "priority discussion id");
          if (!is_valid_discussion_identifier(normalized_id) ||
              !seen_discussion_ids.contains(normalized_id)) {
            continue;
          }
          normalized_entry = std::string(DISC_PREFIX) + normalized_id;
        } catch (std::invalid_argument const&) {
          continue;
        }
      }
    } else if (raw_entry.starts_with(AGENT_PREFIX)) {
      std::string_view const raw_id = std::string_view(raw_entry).substr(AGENT_PREFIX.size());
      // R12-H5: Reject control characters / embedded NUL / DEL in optional agent priority
      // metadata so malformed persisted entries can never throw out of parent startup.
      if (!is_valid_agent_identifier(raw_id)) {
        continue;
      }
      normalized_entry = raw_entry;
    } else {
      continue;
    }
    if (seen_priority_entries.insert(normalized_entry).second) {
      snapshot.unified_priority_order.push_back(std::move(normalized_entry));
    }
  }
  return snapshot;
}

std::vector<Discussion> DiscussionStore::load() const { return load_snapshot().discussions; }

std::vector<Discussion> DiscussionStore::load_and_reconcile_restart(
    DiscussionTimestamp const now) const {
  std::vector<Discussion> discussions = load();
  for (Discussion& discussion : discussions) {
    static_cast<void>(reconcile_discussion_restart(discussion, now));
  }
  return discussions;
}

bool DiscussionStore::conflicts_with_workspace(std::filesystem::path const& workspace_path) const {
  if (workspace_path.empty()) {
    return false;
  }
  std::filesystem::path const store_parent = store_path.parent_path();
  return base::is_path_within_directory(store_path, workspace_path) ||
         base::is_path_within_directory(store_parent, workspace_path);
}

void DiscussionStore::save(std::vector<Discussion> const& discussions,
                           std::vector<std::string> const& unified_priority_order) const {
  bool const write_v3 = std::ranges::any_of(discussions, discussion_requires_v3_format);
  discussion_persistence::DiscussionStoreRecord record;
  record.set_format_version(write_v3 ? FORMAT_VERSION_V3 : FORMAT_VERSION_V2);
  for (std::string const& entry : unified_priority_order) {
    if (!entry.empty()) {
      record.add_unified_priority_order(entry);
    }
  }

  for (Discussion const& discussion : discussions) {
    discussion_persistence::DiscussionRecord* const entry = record.add_discussions();
    entry->set_id(discussion.id.value());
    entry->set_topic(discussion.topic);
    entry->set_tray_key(discussion.location.tray_key);
    entry->set_tray_label(discussion.location.tray_label);
    entry->set_workspace_path(discussion.location.workspace_path.string());
    entry->set_is_git_repository(discussion.location.is_git_repository);
    if (write_v3) {
      entry->set_mode(to_proto(discussion.mode));
      if (discussion.manager_provider.has_value()) {
        entry->set_manager_provider(to_proto(*discussion.manager_provider));
      }
      entry->set_autopilot_enabled(discussion.autopilot_enabled);
      if (discussion.autopilot_implementer_provider.has_value()) {
        entry->set_autopilot_implementer_provider(
            to_proto(*discussion.autopilot_implementer_provider));
      }
      entry->set_autopilot_handoff_attempted_revision(
          discussion.autopilot_handoff_attempted_revision);
    }
    for (AgentProvider const provider : discussion.participants) {
      entry->add_participants(to_proto(provider));
    }
    entry->set_state(to_proto(discussion.state));
    entry->set_resolution_status(to_proto(discussion.resolution_status));
    entry->set_needs_action_reason(to_proto(discussion.needs_action_reason));
    if (std::optional<std::string> const& detail = discussion.status_detail; detail.has_value()) {
      entry->set_status_detail(detail.value());
    }
    entry->set_paused(discussion.paused);
    entry->set_burst_in_progress(discussion.burst_in_progress);
    entry->set_settled_before_archive(discussion.settled_before_archive);
    entry->set_burst_number(discussion.burst_number);
    entry->set_burst_turns_completed(discussion.burst_turns_completed);
    entry->set_brief_revision(discussion.brief_revision);
    entry->set_brief_nudge_sequence(discussion.brief_nudge_sequence);
    entry->set_summary_revision(discussion.summary_revision);
    entry->set_last_seen_summary_revision(discussion.last_seen_summary_revision);
    entry->set_handoff_summary_revision(discussion.handoff_summary_revision);
    entry->set_next_attempt_id(discussion.next_attempt_id);
    if (!discussion.active_turns.empty()) {
      DiscussionActiveTurn const& primary = discussion.active_turns.front();
      entry->set_active_attempt_id(primary.attempt_id);
      entry->set_active_turn_provider(to_proto(primary.provider));
      entry->set_active_turn_role(to_proto(primary.role));
      if (primary.started_at.has_value()) {
        entry->set_has_active_turn_started_at(true);
        entry->set_active_turn_started_at_ms(primary.started_at->milliseconds_since_epoch());
      }
      if (write_v3) {
        for (DiscussionActiveTurn const& active : discussion.active_turns) {
          discussion_persistence::DiscussionActiveTurnRecord* const out_active =
              entry->add_active_turns();
          out_active->set_attempt_id(active.attempt_id);
          out_active->set_provider(to_proto(active.provider));
          out_active->set_role(to_proto(active.role));
          if (active.started_at.has_value()) {
            out_active->set_has_started_at(true);
            out_active->set_started_at_ms(active.started_at->milliseconds_since_epoch());
          }
        }
      }
    } else {
      entry->set_active_attempt_id(0U);
    }
    if (std::optional<AgentSessionId> const& implementer = discussion.bound_implementer_session_id;
        implementer.has_value()) {
      entry->set_bound_implementer_session_id(implementer.value().value());
    }
    if (std::optional<AgentProvider> const provider = discussion.bound_implementer_provider;
        provider.has_value()) {
      entry->set_bound_implementer_provider(to_proto(provider.value()));
    }
    if (std::optional<std::string> const& handoff_prompt = discussion.approved_handoff_prompt;
        handoff_prompt.has_value()) {
      entry->set_approved_handoff_prompt(*handoff_prompt);
    }
    if (std::optional<std::string> const& ledger_item = discussion.ledger_item_id;
        ledger_item.has_value()) {
      entry->set_ledger_item_id(*ledger_item);
    }
    if (std::optional<std::string> const& start_commit = discussion.implementer_start_commit;
        start_commit.has_value()) {
      entry->set_implementer_start_commit(*start_commit);
    }
    if (std::optional<std::string> const& diff_base = discussion.explicit_diff_base;
        diff_base.has_value()) {
      entry->set_explicit_diff_base(*diff_base);
    }
    entry->set_next_checkpoint_sequence(discussion.next_checkpoint_sequence);
    for (CodingReviewCheckpoint const& chk : discussion.review_checkpoints) {
      write_checkpoint_proto(chk, entry->add_review_checkpoints());
    }
    entry->set_current_brief(discussion.current_brief);
    for (DiscussionDecisionPoint const& pt : discussion.current_points) {
      write_point_proto(pt, entry->add_current_points());
    }
    for (DiscussionPointStance const& st : discussion.current_stances) {
      write_stance_proto(st, entry->add_current_stances());
    }
    for (std::string const& ref : discussion.current_refs) {
      entry->add_current_refs(ref);
    }
    for (std::string const& assumption : discussion.working_assumptions) {
      entry->add_working_assumptions(assumption);
    }
    for (DiscussionUserDecision const& dec : discussion.batched_user_decisions) {
      write_user_decision_proto(dec, entry->add_batched_user_decisions());
    }
    for (DiscussionTrailItem const& tr : discussion.curated_trail) {
      write_trail_proto(tr, entry->add_curated_trail());
    }
    for (DiscussionUserNudge const& nd : discussion.nudges) {
      discussion_persistence::DiscussionUserNudgeRecord* const out_nudge = entry->add_nudges();
      out_nudge->set_sequence(nd.sequence);
      out_nudge->set_message(nd.message);
      out_nudge->set_created_at_ms(nd.created_at.milliseconds_since_epoch());
      out_nudge->set_addressed(nd.addressed);
      for (std::string const& answered_id : nd.answered_decision_ids) {
        out_nudge->add_answered_decision_ids(answered_id);
      }
    }
    for (DiscussionTurn const& tr : discussion.turns) {
      discussion_persistence::DiscussionTurnRecord* const out_turn = entry->add_turns();
      out_turn->set_turn_number(tr.turn_number);
      out_turn->set_burst_number(tr.burst_number);
      out_turn->set_provider(to_proto(tr.provider));
      out_turn->set_role(to_proto(tr.role));
      out_turn->set_verdict(to_proto(tr.verdict));
      out_turn->set_hard_blocked(tr.hard_blocked);
      out_turn->set_hard_block_kind(to_proto(tr.hard_block_kind));
      if (tr.hard_block_reason.has_value()) {
        out_turn->set_hard_block_reason(*tr.hard_block_reason);
      }
      out_turn->set_prose(tr.prose);
      if (tr.brief.has_value()) {
        out_turn->set_brief(*tr.brief);
      }
      if (tr.disputed_decision.has_value()) {
        out_turn->set_disputed_decision(*tr.disputed_decision);
      }
      if (tr.evidence.has_value()) {
        out_turn->set_evidence(*tr.evidence);
      }
      if (tr.resolution_condition.has_value()) {
        out_turn->set_resolution_condition(*tr.resolution_condition);
      }
      for (std::string const& ref : tr.refs) {
        out_turn->add_refs(ref);
      }
      for (std::string const& assumption : tr.working_assumptions) {
        out_turn->add_working_assumptions(assumption);
      }
      for (DiscussionUserDecision const& dec : tr.deferred_user_decisions) {
        write_user_decision_proto(dec, out_turn->add_deferred_user_decisions());
      }
      for (DiscussionDecisionPoint const& pt : tr.points) {
        write_point_proto(pt, out_turn->add_points());
      }
      for (DiscussionPointStance const& st : tr.point_stances) {
        write_stance_proto(st, out_turn->add_point_stances());
      }
      for (DiscussionDecisionPoint const& pt : tr.new_points) {
        write_point_proto(pt, out_turn->add_new_points());
      }
      for (DiscussionTrailItem const& ti : tr.trail) {
        write_trail_proto(ti, out_turn->add_trail());
      }
      out_turn->set_stderr_diagnostics(tr.stderr_diagnostics);
      out_turn->set_tool_denial_detected(tr.tool_denial_detected);
      out_turn->set_brief_revision(tr.brief_revision);
      out_turn->set_created_at_ms(tr.created_at.milliseconds_since_epoch());
    }
    entry->set_last_failure_diagnostics(discussion.last_failure_diagnostics);
    entry->set_state_entered_at_ms(discussion.state_entered_at.milliseconds_since_epoch());
    entry->set_last_activity_at_ms(discussion.last_activity_at.milliseconds_since_epoch());
  }

  std::error_code status_error;
  std::filesystem::file_status const dest_status =
      std::filesystem::symlink_status(store_path, status_error);
  if (status_error == std::error_code{} && std::filesystem::is_symlink(dest_status)) {
    throw std::invalid_argument("discussion store path must not be a symlink: " +
                                store_path.string());
  }
  std::filesystem::path const directory = store_path.parent_path();
  for (Discussion const& discussion : discussions) {
    if (conflicts_with_workspace(discussion.location.workspace_path)) {
      throw std::invalid_argument(
          "discussion store path must not be inside a discussion workspace: " +
          store_path.string());
    }
  }

  std::string serialized;
  if (!record.SerializeToString(&serialized)) {
    throw std::runtime_error("failed to serialize discussion store");
  }

  std::filesystem::create_directories(directory);

  std::string temp_template = (directory / ".discussions.tmp.XXXXXX").string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw_errno("create temporary discussion store file");
  }
  std::filesystem::path const temp_path(temp_template);
  try {
    base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
    if (::fchmod(owned.get().value(), STORE_FILE_MODE) != 0) {
      throw_errno("set mode on temporary discussion store file");
    }
    write_all_bytes(owned.get(), serialized);
    if (::fsync(owned.get().value()) != 0) {
      throw_errno("fsync temporary discussion store file");
    }
  } catch (...) {
    std::error_code remove_error;
    std::filesystem::remove(temp_path, remove_error);
    throw;
  }

  if (::rename(temp_path.c_str(), store_path.c_str()) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove(temp_path, remove_error);
    throw std::system_error(saved_errno, std::generic_category(), "rename discussion store file");
  }
  // Once rename succeeds, the new store file is atomically installed on disk. Directory sync is
  // best-effort so a post-rename dir-sync failure can never cause callers to roll back memory out
  // of sync with the committed file.
  best_effort_sync_directory(directory);
}

}  // namespace moe::parent
