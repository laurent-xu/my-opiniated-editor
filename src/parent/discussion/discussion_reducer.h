#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_turn_parser.h"

namespace moe::parent {

struct DiscussionCreateRequest {
  DiscussionId id;
  std::string topic;
  DiscussionLocation location;
  std::vector<AgentProvider> participants = {
      AgentProvider::ANTIGRAVITY,
      AgentProvider::CODEX,
  };
  DiscussionMode mode = DiscussionMode::SYNTHESIS;
  std::optional<AgentProvider> manager_provider = std::nullopt;
  bool autopilot_enabled = false;
  std::optional<AgentProvider> autopilot_implementer_provider = std::nullopt;
};

struct DiscussionDispatchPlan {
  std::uint64_t attempt_id = 0U;
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  std::uint32_t turn_number = 1U;
  std::uint32_t burst_number = 1U;
  std::uint32_t max_nudge_sequence = 0U;
};

struct DiscussionTurnCommitInput {
  std::uint64_t attempt_id = 0U;
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  ParsedDiscussionTurnPayload payload;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
  std::uint32_t dispatched_nudge_sequence = 0U;
};

struct DiscussionTurnFailureInput {
  std::uint64_t attempt_id = 0U;
  std::string message;
  std::string stderr_diagnostics;
  bool blocking_tool_denial = false;
};

[[nodiscard]] std::optional<std::string> validate_discussion_mode_config(
    DiscussionMode mode, std::optional<AgentProvider> manager_provider,
    std::vector<AgentProvider> const& participants);

[[nodiscard]] Discussion create_discussion(DiscussionCreateRequest request,
                                           DiscussionTimestamp now);

[[nodiscard]] std::vector<DiscussionPointSummary> compute_point_summaries(
    Discussion const& discussion);

[[nodiscard]] std::vector<AgentProvider> compute_alternative_pending_providers(
    Discussion const& discussion, DiscussionPointSummary const& summary,
    DiscussionPointStance const& stance);

[[nodiscard]] bool is_brief_fully_verified(Discussion const& discussion);

[[nodiscard]] bool is_brief_synthesized(Discussion const& discussion);

[[nodiscard]] std::optional<AgentProvider> resolve_autopilot_implementer_provider(
    Discussion const& discussion) noexcept;

[[nodiscard]] bool discussion_eligible_for_autopilot_handoff(Discussion const& discussion);

[[nodiscard]] std::optional<std::string> validate_turn_payload_for_dispatch(
    Discussion const& discussion, DiscussionTurnRole role,
    ParsedDiscussionTurnPayload const& payload);

[[nodiscard]] std::vector<DiscussionDispatchPlan> next_discussion_dispatches(
    Discussion const& discussion);

[[nodiscard]] std::optional<DiscussionDispatchPlan> next_discussion_dispatch(
    Discussion const& discussion);

void mark_turns_dispatched(Discussion& discussion, std::vector<DiscussionDispatchPlan> const& plans,
                           DiscussionTimestamp now);

void mark_turn_dispatched(Discussion& discussion, DiscussionDispatchPlan const& plan,
                          DiscussionTimestamp now);

bool apply_discussion_turn(Discussion& discussion, DiscussionTurnCommitInput input,
                           DiscussionTimestamp now);

bool apply_discussion_turn_failure(Discussion& discussion,
                                   DiscussionTurnFailureInput const& failure,
                                   DiscussionTimestamp now);

void append_discussion_nudge(Discussion& discussion, std::string message, DiscussionTimestamp now,
                             std::vector<std::string> const& answered_decision_ids = {});

void pause_discussion(Discussion& discussion);

void resume_discussion(Discussion& discussion, DiscussionTimestamp now);

void cancel_active_discussion_turn(Discussion& discussion, DiscussionTimestamp now);

bool mark_discussion_seen(Discussion& discussion, std::uint64_t seen_summary_revision,
                          DiscussionTimestamp now);

bool reconcile_discussion_restart(Discussion& discussion, DiscussionTimestamp now);

bool retry_discussion_turn(Discussion& discussion, DiscussionTimestamp now);

void archive_discussion(Discussion& discussion, DiscussionTimestamp now);

bool reopen_archived_discussion(Discussion& discussion, DiscussionTimestamp now);

}  // namespace moe::parent
