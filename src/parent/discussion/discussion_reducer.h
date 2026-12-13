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
};

struct DiscussionDispatchPlan {
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  std::uint32_t turn_number = 1U;
  std::uint32_t burst_number = 1U;
  std::uint32_t max_nudge_sequence = 0U;
};

struct DiscussionTurnCommitInput {
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  ParsedDiscussionTurnPayload payload;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
  std::uint32_t dispatched_nudge_sequence = 0U;
  bool thread_visible = false;
};

struct DiscussionTurnFailureInput {
  std::string message;
  std::string stderr_diagnostics;
  bool blocking_tool_denial = false;
};

[[nodiscard]] Discussion create_discussion(DiscussionCreateRequest request,
                                           DiscussionTimestamp now);

[[nodiscard]] std::vector<DiscussionPointSummary> compute_point_summaries(
    Discussion const& discussion);

[[nodiscard]] bool is_brief_fully_verified(Discussion const& discussion);

[[nodiscard]] std::optional<DiscussionDispatchPlan> next_discussion_dispatch(
    Discussion const& discussion);

void mark_turn_dispatched(Discussion& discussion, DiscussionDispatchPlan const& plan,
                          DiscussionTimestamp now);

void apply_discussion_turn(Discussion& discussion, DiscussionTurnCommitInput input,
                           DiscussionTimestamp now);

void apply_discussion_turn_failure(Discussion& discussion,
                                   DiscussionTurnFailureInput const& failure,
                                   DiscussionTimestamp now);

void append_discussion_nudge(Discussion& discussion, std::string message, DiscussionTimestamp now);

void pause_discussion(Discussion& discussion);

void resume_discussion(Discussion& discussion, DiscussionTimestamp now);

void cancel_active_discussion_turn(Discussion& discussion, DiscussionTimestamp now);

bool mark_discussion_seen(Discussion& discussion, DiscussionTimestamp now);

bool reconcile_discussion_restart(Discussion& discussion, DiscussionTimestamp now);

bool retry_discussion_turn(Discussion& discussion, DiscussionTimestamp now);

void archive_discussion(Discussion& discussion, DiscussionTimestamp now);

}  // namespace moe::parent
