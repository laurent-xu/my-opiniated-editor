#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_snapshot.h"

namespace moe::parent {

struct DiscussionRepairPromptInput {
  std::string_view previous_response;
  std::string_view parse_error;
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  std::uint32_t turn_number = 1U;
  std::vector<DiscussionDecisionPoint> current_points;
};

[[nodiscard]] std::string build_discussion_turn_prompt(Discussion const& discussion,
                                                       AgentProvider provider,
                                                       DiscussionTurnRole role,
                                                       std::uint32_t next_turn_number);

[[nodiscard]] std::string build_discussion_repair_prompt(DiscussionRepairPromptInput const& input);

[[nodiscard]] std::string build_coding_review_prompt(Discussion const& discussion,
                                                     CodingReviewCheckpoint const& checkpoint,
                                                     DiscussionSnapshot const& snapshot);

}  // namespace moe::parent
