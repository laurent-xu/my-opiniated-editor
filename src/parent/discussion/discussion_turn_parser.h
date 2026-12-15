#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"

namespace moe::parent {

struct ProviderResponseInput {
  AgentProvider provider = AgentProvider::ANTIGRAVITY;
  std::string_view stdout_bytes;
  std::string_view stderr_bytes;
  std::optional<std::string_view> last_message_file_bytes = std::nullopt;
  std::optional<std::string_view> stdout_tail_lines = std::nullopt;
  bool stdout_truncated = false;
  bool stdout_oversized_line = false;
  std::size_t stdout_tail_lines_after_oversized = 0U;
};

struct ProviderResponseExtraction {
  std::optional<std::string> response_text = std::nullopt;
  std::optional<std::string> provider_error = std::nullopt;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
  bool blocking_tool_denial = false;
};

struct ParsedDiscussionTurnPayload {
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
  bool has_working_assumptions = false;
  std::vector<std::string> working_assumptions;
  std::vector<DiscussionUserDecision> deferred_user_decisions;
  bool has_points = false;
  std::vector<DiscussionDecisionPoint> points;
  std::vector<DiscussionPointStance> point_stances;
  std::vector<DiscussionDecisionPoint> new_points;
  bool has_trail = false;
  std::vector<DiscussionTrailItem> trail;
};

struct ParsedDiscussionTurnResult {
  std::optional<ParsedDiscussionTurnPayload> payload = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

struct DiscussionLiveProgressUpdate {
  std::string summary;
  bool counts_as_step = false;
};

[[nodiscard]] bool detect_tool_denial_in_stderr(std::string_view stderr_bytes) noexcept;

[[nodiscard]] std::optional<DiscussionLiveProgressUpdate> parse_provider_progress_line(
    AgentProvider provider, std::string_view line);

[[nodiscard]] ProviderResponseExtraction extract_provider_response(
    ProviderResponseInput const& input);

[[nodiscard]] ParsedDiscussionTurnResult parse_discussion_turn_trailer(
    AgentProvider provider, std::string_view response_text, std::uint32_t turn_number);

[[nodiscard]] std::string extract_prose_before_terminal_fence(std::string_view response_text);

}  // namespace moe::parent
