#include "src/parent/discussion/discussion_turn_parser.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/base/ascii_whitespace.h"
#include "src/parent/discussion/discussion_wire.pb.h"

namespace moe::parent {
namespace {

std::string lowercase_ascii(std::string_view const input) {
  std::string result;
  result.reserve(input.size());
  for (unsigned char const ch : input) {
    result.push_back(static_cast<char>(std::tolower(ch)));
  }
  return result;
}

std::string uppercase_ascii(std::string_view const input) {
  std::string result;
  result.reserve(input.size());
  for (unsigned char const ch : input) {
    result.push_back(static_cast<char>(std::toupper(ch)));
  }
  return result;
}

std::string trim_sv(std::string_view const raw) {
  return base::trim_ascii_whitespace(std::string(raw));
}

std::optional<std::string> non_empty_trimmed(std::string_view const raw) {
  std::string trimmed = trim_sv(raw);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  return trimmed;
}

template <typename MessageT>
bool parse_json_message(std::string_view const json, MessageT& out, std::string& error) {
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  absl::Status const status = google::protobuf::json::JsonStringToMessage(json, &out, options);
  if (!status.ok()) {
    error = std::string(status.message());
    return false;
  }
  return true;
}

struct ExtractedTrailerBlock {
  std::string prose;
  std::string json;
};

bool is_json_fence_tag(std::string_view const raw_tag) {
  std::string const lowered = lowercase_ascii(trim_sv(raw_tag));
  return lowered.empty() || lowered == "json";
}

std::optional<ExtractedTrailerBlock> extract_last_json_block(std::string_view const response_text) {
  std::vector<std::pair<std::size_t, std::size_t>> fenced_ranges;
  std::vector<std::string> fenced_bodies;

  std::size_t pos = 0U;
  while (pos < response_text.size()) {
    std::size_t const line_start = pos;
    std::size_t const line_end = response_text.find('\n', pos);
    std::size_t const next_pos =
        line_end == std::string_view::npos ? response_text.size() : line_end + 1U;
    std::string_view const line = response_text.substr(line_start, next_pos - line_start);
    std::string const trimmed_line = trim_sv(line);
    if (trimmed_line.starts_with("```") && is_json_fence_tag(trimmed_line.substr(3U))) {
      std::size_t const body_start = next_pos;
      std::size_t scan = body_start;
      std::optional<std::size_t> close_start;
      std::size_t close_end = response_text.size();
      while (scan < response_text.size()) {
        std::size_t const scan_end = response_text.find('\n', scan);
        std::size_t const scan_next =
            scan_end == std::string_view::npos ? response_text.size() : scan_end + 1U;
        std::string_view const scan_line = response_text.substr(scan, scan_next - scan);
        if (trim_sv(scan_line) == "```") {
          close_start = scan;
          close_end = scan_next;
          break;
        }
        scan = scan_next;
      }
      if (close_start.has_value()) {
        std::string body = trim_sv(response_text.substr(body_start, *close_start - body_start));
        if (body.starts_with('{') && body.ends_with('}')) {
          fenced_ranges.emplace_back(line_start, close_end);
          fenced_bodies.push_back(std::move(body));
        }
        pos = close_end;
        continue;
      }
    }
    pos = next_pos;
  }

  if (!fenced_bodies.empty()) {
    std::size_t const fence_start = fenced_ranges.back().first;
    return ExtractedTrailerBlock{
        .prose = trim_sv(response_text.substr(0U, fence_start)),
        .json = std::move(fenced_bodies.back()),
    };
  }

  std::string trimmed = trim_sv(response_text);
  if (trimmed.starts_with('{') && trimmed.ends_with('}')) {
    return ExtractedTrailerBlock{
        .prose = {},
        .json = std::move(trimmed),
    };
  }
  return std::nullopt;
}

std::optional<DiscussionTurnVerdict> parse_verdict(std::string_view const raw) {
  std::string const upper = uppercase_ascii(trim_sv(raw));
  if (upper == "PROPOSAL") {
    return DiscussionTurnVerdict::PROPOSAL;
  }
  if (upper == "AGREED") {
    return DiscussionTurnVerdict::AGREED;
  }
  if (upper == "PUSHBACK") {
    return DiscussionTurnVerdict::PUSHBACK;
  }
  return std::nullopt;
}

std::optional<DiscussionPointStanceKind> parse_stance_kind(std::string_view const raw) {
  std::string const lower = lowercase_ascii(trim_sv(raw));
  if (lower == "support") {
    return DiscussionPointStanceKind::SUPPORT;
  }
  if (lower == "dissent") {
    return DiscussionPointStanceKind::DISSENT;
  }
  return std::nullopt;
}

struct AgyTerminalFields {
  std::string_view status;
  std::string_view response;
  std::string_view error;
};

ProviderResponseExtraction extract_codex_response(ProviderResponseInput const& input) {
  ProviderResponseExtraction extraction;
  extraction.stderr_diagnostics = trim_sv(input.stderr_bytes);
  extraction.tool_denial_detected = detect_tool_denial_in_stderr(input.stderr_bytes);

  if (input.last_message_file_bytes.has_value()) {
    if (std::optional<std::string> text = non_empty_trimmed(*input.last_message_file_bytes);
        text.has_value()) {
      extraction.response_text = std::move(text);
      return extraction;
    }
  }

  std::optional<std::string> last_agent_message;
  std::optional<std::string> last_error;
  std::size_t pos = 0U;
  while (pos < input.stdout_bytes.size()) {
    std::size_t const end = input.stdout_bytes.find('\n', pos);
    std::size_t const next = end == std::string_view::npos ? input.stdout_bytes.size() : end + 1U;
    std::string const line = trim_sv(input.stdout_bytes.substr(pos, next - pos));
    pos = next;
    if (line.empty() || !line.starts_with('{')) {
      continue;
    }
    discussion_wire::CodexJsonlEventWire event;
    std::string ignored_error;
    if (!parse_json_message(line, event, ignored_error)) {
      continue;
    }
    if (event.type() == "item.completed" && event.has_item() &&
        event.item().type() == "agent_message" && !event.item().text().empty()) {
      last_agent_message = event.item().text();
    } else if ((event.type() == "error" || event.type() == "turn.failed") &&
               !event.message().empty()) {
      last_error = event.message();
    }
  }

  if (last_agent_message.has_value()) {
    extraction.response_text = std::move(last_agent_message);
  } else if (last_error.has_value()) {
    extraction.provider_error = std::move(last_error);
  } else if (std::optional<std::string> fallback = non_empty_trimmed(input.stdout_bytes);
             fallback.has_value() && !fallback->starts_with("{\"type\":")) {
    extraction.response_text = std::move(fallback);
  } else {
    extraction.provider_error = "codex produced no assistant message";
  }
  extraction.blocking_tool_denial =
      extraction.tool_denial_detected && !extraction.response_text.has_value();
  return extraction;
}

ProviderResponseExtraction extract_agy_response(ProviderResponseInput const& input) {
  ProviderResponseExtraction extraction;
  extraction.stderr_diagnostics = trim_sv(input.stderr_bytes);
  extraction.tool_denial_detected = detect_tool_denial_in_stderr(input.stderr_bytes);

  std::optional<std::string> response;
  std::optional<std::string> provider_error;
  bool saw_terminal_result = false;

  auto handle_terminal_status = [&](AgyTerminalFields const& fields) {
    saw_terminal_result = true;
    std::string const status = uppercase_ascii(trim_sv(fields.status));
    if (status != "SUCCESS" || !fields.error.empty()) {
      response.reset();
      if (!fields.error.empty()) {
        provider_error = std::string(fields.error);
      } else if (!status.empty()) {
        provider_error = "agy returned non-SUCCESS status: " + status;
      } else {
        provider_error = "agy result missing status";
      }
      return;
    }
    provider_error.reset();
    response = non_empty_trimmed(fields.response);
  };

  std::size_t pos = 0U;
  while (pos < input.stdout_bytes.size()) {
    std::size_t const end = input.stdout_bytes.find('\n', pos);
    std::size_t const next = end == std::string_view::npos ? input.stdout_bytes.size() : end + 1U;
    std::string const line = trim_sv(input.stdout_bytes.substr(pos, next - pos));
    pos = next;
    if (line.empty() || !line.starts_with('{')) {
      continue;
    }
    discussion_wire::AgyEnvelopeWire envelope;
    std::string ignored_error;
    if (!parse_json_message(line, envelope, ignored_error)) {
      continue;
    }
    if (envelope.event() == "result" && envelope.has_result()) {
      handle_terminal_status(AgyTerminalFields{
          .status = envelope.result().status(),
          .response = envelope.result().response(),
          .error = envelope.result().error(),
      });
    } else if (envelope.event().empty() &&
               (!envelope.status().empty() || !envelope.response().empty() ||
                !envelope.error().empty())) {
      handle_terminal_status(AgyTerminalFields{
          .status = envelope.status(),
          .response = envelope.response(),
          .error = envelope.error(),
      });
    }
  }

  if (provider_error.has_value()) {
    extraction.provider_error = std::move(provider_error);
  } else if (saw_terminal_result && response.has_value()) {
    extraction.response_text = std::move(response);
  } else if (saw_terminal_result) {
    extraction.provider_error = "agy returned empty response with SUCCESS status";
  } else {
    extraction.provider_error = "agy produced no structured result payload";
  }
  extraction.blocking_tool_denial =
      extraction.tool_denial_detected && !extraction.response_text.has_value();
  return extraction;
}

ProviderResponseExtraction extract_claude_response(ProviderResponseInput const& input) {
  ProviderResponseExtraction extraction;
  extraction.stderr_diagnostics = trim_sv(input.stderr_bytes);
  extraction.tool_denial_detected = detect_tool_denial_in_stderr(input.stderr_bytes);

  std::string const trimmed = trim_sv(input.stdout_bytes);
  if (trimmed.empty()) {
    extraction.provider_error = "claude produced empty output";
    extraction.blocking_tool_denial = extraction.tool_denial_detected;
    return extraction;
  }

  discussion_wire::ClaudeJsonEnvelopeWire envelope;
  std::string parse_error;
  if (!parse_json_message(trimmed, envelope, parse_error)) {
    extraction.provider_error = "failed to parse claude JSON envelope: " + parse_error;
    extraction.blocking_tool_denial = extraction.tool_denial_detected;
    return extraction;
  }
  if (envelope.is_error()) {
    extraction.provider_error =
        envelope.result().empty() ? "claude returned error result" : envelope.result();
    extraction.blocking_tool_denial = extraction.tool_denial_detected;
    return extraction;
  }
  if (std::optional<std::string> text = non_empty_trimmed(envelope.result()); text.has_value()) {
    extraction.response_text = std::move(text);
  } else {
    extraction.provider_error = "claude returned empty result field";
  }
  extraction.blocking_tool_denial =
      extraction.tool_denial_detected && !extraction.response_text.has_value();
  return extraction;
}

}  // namespace

bool detect_tool_denial_in_stderr(std::string_view const stderr_bytes) noexcept {
  if (stderr_bytes.empty()) {
    return false;
  }
  std::string const lowered = lowercase_ascii(stderr_bytes);
  constexpr std::array<std::string_view, 7> NEEDLES = {
      "soft-denied",   "soft denied", "permission denied", "tool denied",
      "action denied", "denied by",   "rejects approval",
  };
  return std::ranges::any_of(NEEDLES, [&](std::string_view const needle) {
    return lowered.find(needle) != std::string::npos;
  });
}

ProviderResponseExtraction extract_provider_response(ProviderResponseInput const& input) {
  switch (input.provider) {
    case AgentProvider::CODEX:
      return extract_codex_response(input);
    case AgentProvider::ANTIGRAVITY:
      return extract_agy_response(input);
    case AgentProvider::CLAUDE_CODE:
      return extract_claude_response(input);
  }
  return ProviderResponseExtraction{
      .provider_error = "unknown discussion provider",
      .stderr_diagnostics = trim_sv(input.stderr_bytes),
  };
}

ParsedDiscussionTurnResult parse_discussion_turn_trailer(AgentProvider const provider,
                                                         std::string_view const response_text,
                                                         std::uint32_t const turn_number) {
  std::optional<ExtractedTrailerBlock> block = extract_last_json_block(response_text);
  if (!block.has_value()) {
    return {.error = "missing fenced JSON trailer block"};
  }

  discussion_wire::DiscussionTurnTrailerWire wire;
  std::string json_error;
  if (!parse_json_message(block->json, wire, json_error)) {
    return {.error = "invalid JSON trailer: " + json_error};
  }

  std::optional<DiscussionTurnVerdict> const verdict = parse_verdict(wire.verdict());
  if (!verdict.has_value()) {
    return {.error = "verdict must be PROPOSAL, AGREED, or PUSHBACK"};
  }

  ParsedDiscussionTurnPayload payload;
  payload.verdict = *verdict;
  payload.hard_blocked = wire.hard_blocked();
  payload.hard_block_reason = non_empty_trimmed(wire.hard_block_reason());
  payload.prose = std::move(block->prose);
  payload.brief = non_empty_trimmed(wire.brief());
  payload.disputed_decision = non_empty_trimmed(wire.disputed_decision());
  payload.evidence = non_empty_trimmed(wire.evidence());
  payload.resolution_condition = non_empty_trimmed(wire.resolution_condition());

  if (payload.verdict == DiscussionTurnVerdict::PUSHBACK && !payload.hard_blocked) {
    if (!payload.disputed_decision.has_value() || !payload.evidence.has_value() ||
        !payload.resolution_condition.has_value()) {
      return {.error =
                  "PUSHBACK requires non-empty disputed_decision, evidence, and "
                  "resolution_condition"};
    }
  }

  for (std::string const& ref : wire.refs()) {
    if (std::optional<std::string> trimmed = non_empty_trimmed(ref); trimmed.has_value()) {
      payload.refs.push_back(std::move(*trimmed));
    }
  }

  for (std::string const& assumption : wire.working_assumptions()) {
    if (std::optional<std::string> trimmed = non_empty_trimmed(assumption); trimmed.has_value()) {
      payload.working_assumptions.push_back(std::move(*trimmed));
    }
  }

  for (discussion_wire::DiscussionUserDecisionWire const& item : wire.deferred_user_decisions()) {
    std::optional<std::string> question = non_empty_trimmed(item.question());
    if (!question.has_value()) {
      return {.error = "deferred_user_decisions item requires a non-empty question"};
    }
    DiscussionUserDecision decision;
    decision.id = trim_sv(item.id());
    decision.question = std::move(*question);
    for (std::string const& opt : item.options()) {
      if (std::optional<std::string> trimmed = non_empty_trimmed(opt); trimmed.has_value()) {
        decision.options.push_back(std::move(*trimmed));
      }
    }
    decision.recommendation = trim_sv(item.recommendation());
    payload.deferred_user_decisions.push_back(std::move(decision));
  }

  for (std::string const& resolved_id : wire.resolved_user_decision_ids()) {
    if (std::optional<std::string> trimmed = non_empty_trimmed(resolved_id); trimmed.has_value()) {
      payload.resolved_user_decision_ids.push_back(std::move(*trimmed));
    }
  }

  auto parse_point = [&](discussion_wire::DiscussionDecisionPointWire const& wire_point,
                         bool const is_new_point,
                         std::vector<DiscussionDecisionPoint>& dest) -> std::optional<std::string> {
    std::string const id = trim_sv(wire_point.point_id());
    if (!is_valid_discussion_identifier(id)) {
      return "decision point requires a valid point_id";
    }
    std::uint32_t const revision =
        wire_point.revision() == 0U && is_new_point ? 1U : wire_point.revision();
    if (revision == 0U) {
      return "decision point '" + id + "' requires revision >= 1";
    }
    std::optional<std::string> title = non_empty_trimmed(wire_point.title());
    std::optional<std::string> recommendation = non_empty_trimmed(wire_point.recommendation());
    if (!title.has_value() || !recommendation.has_value()) {
      return "decision point '" + id + "' requires non-empty title and recommendation";
    }
    dest.push_back(DiscussionDecisionPoint{
        .id = DecisionPointId(id),
        .revision = revision,
        .title = std::move(*title),
        .recommendation = std::move(*recommendation),
        .raised_by = provider,
        .outside_signed_off_brief = is_new_point,
    });
    return std::nullopt;
  };

  for (discussion_wire::DiscussionDecisionPointWire const& wire_point : wire.points()) {
    if (std::optional<std::string> err = parse_point(wire_point, false, payload.points);
        err.has_value()) {
      return {.error = std::move(err)};
    }
  }
  for (discussion_wire::DiscussionDecisionPointWire const& wire_point : wire.new_points()) {
    if (std::optional<std::string> err = parse_point(wire_point, true, payload.new_points);
        err.has_value()) {
      return {.error = std::move(err)};
    }
  }

  for (discussion_wire::DiscussionPointStanceWire const& wire_stance : wire.point_stances()) {
    std::string const point_id = trim_sv(wire_stance.point_id());
    if (!is_valid_discussion_identifier(point_id)) {
      return {.error = "point_stances entry requires a valid point_id"};
    }
    if (wire_stance.revision() == 0U) {
      return {.error = "point_stances entry for '" + point_id + "' requires revision >= 1"};
    }
    std::optional<DiscussionPointStanceKind> const stance = parse_stance_kind(wire_stance.stance());
    if (!stance.has_value()) {
      return {.error = "point_stances entry for '" + point_id +
                       "' must set stance to support or dissent"};
    }
    std::string rationale = trim_sv(wire_stance.rationale());
    if (*stance == DiscussionPointStanceKind::DISSENT && rationale.empty()) {
      return {.error = "dissent stance for '" + point_id + "' requires a non-empty rationale"};
    }
    payload.point_stances.push_back(DiscussionPointStance{
        .point_id = DecisionPointId(point_id),
        .revision = wire_stance.revision(),
        .provider = provider,
        .stance = *stance,
        .rationale = std::move(rationale),
        .alternative = non_empty_trimmed(wire_stance.alternative()),
        .turn_number = turn_number,
    });
  }

  for (discussion_wire::DiscussionTrailItemWire const& wire_item : wire.trail()) {
    if (payload.trail.size() >= MAX_DISCUSSION_TRAIL_ITEMS) {
      break;
    }
    std::optional<std::string> title = non_empty_trimmed(wire_item.title());
    std::optional<std::string> summary = non_empty_trimmed(wire_item.summary());
    if (!title.has_value() || !summary.has_value()) {
      continue;
    }
    DiscussionTrailItem item{
        .title = std::move(*title),
        .attribution = trim_sv(wire_item.attribution()),
        .summary = std::move(*summary),
        .source_turns = {},
    };
    for (std::uint32_t const src : wire_item.source_turns()) {
      if (src > 0U) {
        item.source_turns.push_back(src);
      }
    }
    payload.trail.push_back(std::move(item));
  }

  return {.payload = std::move(payload), .error = std::nullopt};
}

}  // namespace moe::parent
