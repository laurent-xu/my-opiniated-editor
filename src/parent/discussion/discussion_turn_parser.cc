#include "src/parent/discussion/discussion_turn_parser.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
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

std::string sanitize_utf8_prose(std::string_view const raw) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t idx = 0U; idx < raw.size();) {
    auto const b0 = static_cast<unsigned char>(raw[idx]);
    if (b0 < 0x80U) {
      if (b0 == '\n' || b0 == '\r' || b0 == '\t' || (b0 >= 0x20U && b0 != 0x7fU)) {
        out.push_back(static_cast<char>(b0));
      } else {
        out.push_back('?');
      }
      ++idx;
      continue;
    }
    std::size_t seq_len = 0U;
    bool valid = false;
    if (b0 >= 0xc2U && b0 <= 0xdfU && idx + 2U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      valid = (b1 >= 0x80U && b1 <= 0xbfU);
      seq_len = 2U;
    } else if (b0 >= 0xe0U && b0 <= 0xefU && idx + 3U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xe0U) {
        b1_ok = (b1 >= 0xa0U && b1 <= 0xbfU);
      } else if (b0 == 0xedU) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x9fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU);
      seq_len = 3U;
    } else if (b0 >= 0xf0U && b0 <= 0xf4U && idx + 4U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      auto const b3 = static_cast<unsigned char>(raw[idx + 3U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xf0U) {
        b1_ok = (b1 >= 0x90U && b1 <= 0xbfU);
      } else if (b0 == 0xf4U) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x8fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU) && (b3 >= 0x80U && b3 <= 0xbfU);
      seq_len = 4U;
    }
    if (valid) {
      out.append(raw.substr(idx, seq_len));
      idx += seq_len;
    } else {
      out.push_back('?');
      ++idx;
    }
  }
  return out;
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

struct TerminalBlockExtraction {
  std::optional<ExtractedTrailerBlock> block = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

bool is_json_fence_tag(std::string_view const raw_tag) {
  std::string const lowered = lowercase_ascii(trim_sv(raw_tag));
  return lowered.empty() || lowered == "json";
}

TerminalBlockExtraction extract_terminal_json_block(std::string_view const response_text) {
  struct FencedBlock {
    std::size_t open_start = 0U;
    std::size_t body_start = 0U;
    std::size_t close_start = 0U;
    std::size_t close_end = 0U;
    std::string tag;
  };

  std::vector<FencedBlock> blocks;
  bool in_fence = false;
  FencedBlock current;

  std::size_t pos = 0U;
  while (pos < response_text.size()) {
    std::size_t const line_start = pos;
    std::size_t const line_end = response_text.find('\n', pos);
    std::size_t const next_pos =
        line_end == std::string_view::npos ? response_text.size() : line_end + 1U;
    std::string const trimmed_line =
        trim_sv(response_text.substr(line_start, next_pos - line_start));

    if (!in_fence) {
      if (trimmed_line.starts_with("```")) {
        in_fence = true;
        current = FencedBlock{
            .open_start = line_start,
            .body_start = next_pos,
            .close_start = response_text.size(),
            .close_end = response_text.size(),
            .tag = trimmed_line.substr(3U),
        };
      }
    } else if (trimmed_line == "```") {
      current.close_start = line_start;
      current.close_end = next_pos;
      blocks.push_back(std::move(current));
      current = FencedBlock{};
      in_fence = false;
    }
    pos = next_pos;
  }

  if (in_fence) {
    return {.error = "unclosed fenced trailer block at end of response"};
  }

  if (!blocks.empty()) {
    FencedBlock const& last = blocks.back();
    std::string const trailing_after_fence = trim_sv(response_text.substr(last.close_end));
    if (!trailing_after_fence.empty()) {
      return {.error = "missing terminal fenced JSON trailer block"};
    }
    if (!is_json_fence_tag(last.tag)) {
      return {.error = "terminal fenced block is not a JSON trailer"};
    }
    std::string body =
        trim_sv(response_text.substr(last.body_start, last.close_start - last.body_start));
    if (!body.starts_with('{') || !body.ends_with('}')) {
      return {.error = "terminal fenced JSON trailer must contain a JSON object"};
    }
    return {
        .block =
            ExtractedTrailerBlock{
                .prose = trim_sv(response_text.substr(0U, last.open_start)),
                .json = std::move(body),
            },
        .error = std::nullopt,
    };
  }

  std::string trimmed = trim_sv(response_text);
  if (trimmed.starts_with('{') && trimmed.ends_with('}')) {
    return {
        .block =
            ExtractedTrailerBlock{
                .prose = {},
                .json = std::move(trimmed),
            },
        .error = std::nullopt,
    };
  }
  return {.error = "missing fenced JSON trailer block"};
}

bool json_top_level_has_key(std::string_view const json, std::string_view const target_key) {
  int depth = 0;
  bool in_string = false;
  bool escaped = false;
  std::size_t idx = 0U;
  while (idx < json.size()) {
    char const ch = json[idx];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (ch == '\\') {
        escaped = true;
      } else if (ch == '"') {
        in_string = false;
      }
      ++idx;
      continue;
    }
    if (ch == '"') {
      if (depth == 1) {
        ++idx;
        std::string key;
        bool key_escaped = false;
        while (idx < json.size()) {
          char const kch = json[idx];
          if (key_escaped) {
            key.push_back(kch);
            key_escaped = false;
          } else if (kch == '\\') {
            key_escaped = true;
          } else if (kch == '"') {
            break;
          } else {
            key.push_back(kch);
          }
          ++idx;
        }
        if (idx >= json.size()) {
          return false;
        }
        ++idx;
        std::size_t look = idx;
        while (look < json.size() && std::isspace(static_cast<unsigned char>(json[look])) != 0) {
          ++look;
        }
        if (look < json.size() && json[look] == ':' && key == target_key) {
          return true;
        }
        continue;
      }
      in_string = true;
      ++idx;
      continue;
    }
    if (ch == '{' || ch == '[') {
      ++depth;
    } else if (ch == '}' || ch == ']') {
      --depth;
    }
    ++idx;
  }
  return false;
}

std::optional<DiscussionHardBlockKind> parse_hard_block_kind(std::string_view const raw) {
  std::string const lower = lowercase_ascii(trim_sv(raw));
  if (lower.empty() || lower == "user_decision") {
    return DiscussionHardBlockKind::USER_DECISION;
  }
  if (lower == "operational") {
    return DiscussionHardBlockKind::OPERATIONAL;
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

std::string_view suffix_lines(std::string_view const text, std::size_t const line_count) {
  if (line_count == 0U || text.empty()) {
    return {};
  }
  std::size_t end = text.size();
  while (end > 0U && text[end - 1U] == '\n') {
    --end;
  }
  if (end == 0U) {
    return {};
  }
  std::size_t found = 0U;
  std::size_t pos = end;
  while (pos > 0U) {
    if (text[pos - 1U] == '\n') {
      ++found;
      if (found == line_count) {
        return text.substr(pos);
      }
    }
    --pos;
  }
  return text;
}

ProviderResponseExtraction extract_codex_response(ProviderResponseInput const& input) {
  ProviderResponseExtraction extraction;
  extraction.stderr_diagnostics = trim_sv(input.stderr_bytes);
  extraction.tool_denial_detected = detect_tool_denial_in_stderr(input.stderr_bytes);

  std::optional<std::string> last_agent_message;
  std::size_t last_agent_message_seq = 0U;
  std::optional<std::string> last_error;
  std::size_t last_error_seq = 0U;
  bool saw_turn_failed = false;
  std::size_t event_seq = 0U;

  auto scan_codex_jsonl = [&](std::string_view const stream) {
    std::size_t pos = 0U;
    while (pos < stream.size()) {
      std::size_t const end = stream.find('\n', pos);
      std::size_t const next = end == std::string_view::npos ? stream.size() : end + 1U;
      std::string const line = trim_sv(stream.substr(pos, next - pos));
      pos = next;
      if (line.empty() || !line.starts_with('{')) {
        continue;
      }
      discussion_wire::CodexJsonlEventWire event;
      std::string ignored_error;
      if (!parse_json_message(line, event, ignored_error)) {
        continue;
      }
      ++event_seq;
      if (event.type() == "item.completed" && event.has_item() &&
          event.item().type() == "agent_message" && !event.item().text().empty()) {
        last_agent_message = event.item().text();
        last_agent_message_seq = event_seq;
      } else if (event.type() == "turn.failed" || event.type() == "error") {
        if (event.type() == "turn.failed") {
          saw_turn_failed = true;
        }
        last_error = event.message().empty() ? "codex turn failed" : event.message();
        last_error_seq = event_seq;
      }
    }
  };

  scan_codex_jsonl(input.stdout_bytes);
  if ((input.stdout_truncated || input.stdout_oversized_line) &&
      input.stdout_tail_lines.has_value() && !input.stdout_tail_lines->empty()) {
    scan_codex_jsonl(*input.stdout_tail_lines);
  }

  // A terminal turn.failed (or error occurring after the last assistant message) takes precedence
  // over an earlier assistant message or stale -o output file.
  if (saw_turn_failed || (last_error.has_value() && last_error_seq >= last_agent_message_seq)) {
    extraction.provider_error = last_error.value_or("codex turn failed");
    extraction.blocking_tool_denial = extraction.tool_denial_detected;
    return extraction;
  }

  // If an oversized JSONL event was dropped, fail closed unless a verified terminal turn.completed
  // (with no subsequent error) was observed strictly AFTER the last oversized event.
  if (input.stdout_oversized_line) {
    bool saw_turn_completed_after = false;
    std::optional<std::string> agent_message_after;
    std::optional<std::string> error_after;
    std::string_view const post_oversized =
        suffix_lines(input.stdout_tail_lines.value_or(""), input.stdout_tail_lines_after_oversized);
    std::size_t pos = 0U;
    while (pos < post_oversized.size()) {
      std::size_t const end = post_oversized.find('\n', pos);
      std::size_t const next = end == std::string_view::npos ? post_oversized.size() : end + 1U;
      std::string const line = trim_sv(post_oversized.substr(pos, next - pos));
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
        agent_message_after = event.item().text();
      } else if (event.type() == "turn.completed") {
        saw_turn_completed_after = true;
      } else if (event.type() == "turn.failed" || event.type() == "error") {
        error_after = event.message().empty() ? "codex turn failed" : event.message();
      }
    }
    if (error_after.has_value()) {
      extraction.provider_error = std::move(error_after);
      extraction.blocking_tool_denial = extraction.tool_denial_detected;
      return extraction;
    }
    if (!saw_turn_completed_after) {
      extraction.provider_error = "codex emitted oversized JSONL event; terminal outcome uncertain";
      extraction.blocking_tool_denial = extraction.tool_denial_detected;
      return extraction;
    }
    if (input.last_message_file_bytes.has_value()) {
      if (std::optional<std::string> text = non_empty_trimmed(*input.last_message_file_bytes);
          text.has_value()) {
        extraction.response_text = std::move(text);
        return extraction;
      }
    }
    if (agent_message_after.has_value()) {
      extraction.response_text = std::move(agent_message_after);
      return extraction;
    }
    extraction.provider_error = "codex emitted oversized JSONL event; final message unavailable";
    extraction.blocking_tool_denial = extraction.tool_denial_detected;
    return extraction;
  }

  if (input.last_message_file_bytes.has_value()) {
    if (std::optional<std::string> text = non_empty_trimmed(*input.last_message_file_bytes);
        text.has_value()) {
      extraction.response_text = std::move(text);
      return extraction;
    }
  }

  if (last_agent_message.has_value()) {
    extraction.response_text = std::move(last_agent_message);
  } else if (std::optional<std::string> fallback = non_empty_trimmed(input.stdout_bytes);
             !input.stdout_truncated && fallback.has_value() &&
             !fallback->starts_with("{\"type\":")) {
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
  std::vector<std::string> structured_tool_denials;

  auto handle_terminal_status = [&](AgyTerminalFields const& fields,
                                    std::optional<std::string>& dest_response,
                                    std::optional<std::string>& dest_error, bool& dest_saw) {
    dest_saw = true;
    std::string const status = uppercase_ascii(trim_sv(fields.status));
    if (status != "SUCCESS" || !fields.error.empty()) {
      dest_response.reset();
      if (!fields.error.empty()) {
        dest_error = std::string(fields.error);
      } else if (!status.empty()) {
        dest_error = "agy returned non-SUCCESS status: " + status;
      } else {
        dest_error = "agy result missing status";
      }
      return;
    }
    dest_error.reset();
    dest_response = non_empty_trimmed(fields.response);
  };

  auto scan_agy_jsonl = [&](std::string_view const stream, bool const collect_denials,
                            std::optional<std::string>& dest_response,
                            std::optional<std::string>& dest_error, bool& dest_saw) {
    std::size_t pos = 0U;
    while (pos < stream.size()) {
      std::size_t const end = stream.find('\n', pos);
      std::size_t const next = end == std::string_view::npos ? stream.size() : end + 1U;
      std::string const line = trim_sv(stream.substr(pos, next - pos));
      pos = next;
      if (line.empty() || !line.starts_with('{')) {
        continue;
      }
      discussion_wire::AgyEnvelopeWire envelope;
      std::string ignored_error;
      if (!parse_json_message(line, envelope, ignored_error)) {
        continue;
      }
      if (collect_denials && envelope.event() == "step_update" && envelope.has_step_update() &&
          envelope.step_update().has_tool_info() &&
          envelope.step_update().tool_info().has_error()) {
        std::string const& msg = envelope.step_update().tool_info().error().message();
        if (detect_tool_denial_in_stderr(msg)) {
          extraction.tool_denial_detected = true;
          if (structured_tool_denials.size() < 8U) {
            structured_tool_denials.push_back(trim_sv(msg));
          }
        }
      } else if (envelope.event() == "result" && envelope.has_result()) {
        handle_terminal_status(
            AgyTerminalFields{
                .status = envelope.result().status(),
                .response = envelope.result().response(),
                .error = envelope.result().error(),
            },
            dest_response, dest_error, dest_saw);
      } else if (envelope.event().empty() &&
                 (!envelope.status().empty() || !envelope.response().empty() ||
                  !envelope.error().empty())) {
        handle_terminal_status(
            AgyTerminalFields{
                .status = envelope.status(),
                .response = envelope.response(),
                .error = envelope.error(),
            },
            dest_response, dest_error, dest_saw);
      }
    }
  };

  scan_agy_jsonl(input.stdout_bytes, true, response, provider_error, saw_terminal_result);
  if ((input.stdout_truncated || input.stdout_oversized_line) &&
      input.stdout_tail_lines.has_value() && !input.stdout_tail_lines->empty()) {
    scan_agy_jsonl(*input.stdout_tail_lines, true, response, provider_error, saw_terminal_result);
  }

  for (std::string const& denial : structured_tool_denials) {
    if (denial.empty()) {
      continue;
    }
    if (!extraction.stderr_diagnostics.empty()) {
      extraction.stderr_diagnostics.push_back('\n');
    }
    extraction.stderr_diagnostics.append(denial);
  }

  if (provider_error.has_value()) {
    extraction.provider_error = std::move(provider_error);
  } else if (input.stdout_oversized_line) {
    std::optional<std::string> post_response;
    std::optional<std::string> post_error;
    bool post_saw_terminal = false;
    std::string_view const post_oversized =
        suffix_lines(input.stdout_tail_lines.value_or(""), input.stdout_tail_lines_after_oversized);
    scan_agy_jsonl(post_oversized, false, post_response, post_error, post_saw_terminal);
    if (post_error.has_value()) {
      extraction.provider_error = std::move(post_error);
    } else if (post_saw_terminal && post_response.has_value()) {
      extraction.response_text = std::move(post_response);
    } else {
      extraction.provider_error = "agy emitted oversized JSONL event; terminal outcome uncertain";
    }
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

  if (input.stdout_truncated) {
    extraction.provider_error = "claude output exceeded capture limit";
    extraction.blocking_tool_denial = extraction.tool_denial_detected;
    return extraction;
  }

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
  TerminalBlockExtraction extracted = extract_terminal_json_block(response_text);
  if (!extracted.block.has_value()) {
    return {.error = extracted.error.value_or("missing fenced JSON trailer block")};
  }
  ExtractedTrailerBlock& block = extracted.block.value();

  discussion_wire::DiscussionTurnTrailerWire wire;
  std::string json_error;
  if (!parse_json_message(block.json, wire, json_error)) {
    return {.error = "invalid JSON trailer: " + json_error};
  }

  std::optional<DiscussionTurnVerdict> const verdict = parse_verdict(wire.verdict());
  if (!verdict.has_value()) {
    return {.error = "verdict must be PROPOSAL, AGREED, or PUSHBACK"};
  }
  std::optional<DiscussionHardBlockKind> const hard_block_kind =
      parse_hard_block_kind(wire.hard_block_kind());
  if (!hard_block_kind.has_value()) {
    return {.error = "hard_block_kind must be user_decision or operational"};
  }

  ParsedDiscussionTurnPayload payload;
  payload.verdict = verdict.value();
  payload.hard_blocked = wire.hard_blocked();
  payload.hard_block_kind = hard_block_kind.value();
  payload.hard_block_reason = non_empty_trimmed(wire.hard_block_reason());
  payload.prose = trim_sv(sanitize_utf8_prose(block.prose));
  payload.brief = non_empty_trimmed(wire.brief());
  payload.disputed_decision = non_empty_trimmed(wire.disputed_decision());
  payload.evidence = non_empty_trimmed(wire.evidence());
  payload.resolution_condition = non_empty_trimmed(wire.resolution_condition());
  payload.has_working_assumptions = json_top_level_has_key(block.json, "working_assumptions");
  payload.has_points = json_top_level_has_key(block.json, "points");
  payload.has_trail = json_top_level_has_key(block.json, "trail");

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

  constexpr std::size_t MAX_DEFERRED_USER_DECISIONS_PER_TURN = 32U;
  constexpr std::size_t MAX_OPTIONS_PER_USER_DECISION = 16U;
  constexpr std::size_t MAX_USER_DECISION_QUESTION_BYTES = 2048U;
  constexpr std::size_t MAX_USER_DECISION_OPTION_BYTES = 2048U;
  if (std::cmp_greater(wire.deferred_user_decisions_size(), MAX_DEFERRED_USER_DECISIONS_PER_TURN)) {
    return {.error = "deferred_user_decisions exceeds maximum of 32 items per turn"};
  }
  for (discussion_wire::DiscussionUserDecisionWire const& item : wire.deferred_user_decisions()) {
    std::optional<std::string> question = non_empty_trimmed(item.question());
    if (!question.has_value()) {
      return {.error = "deferred_user_decisions item requires a non-empty question"};
    }
    if (question->size() > MAX_USER_DECISION_QUESTION_BYTES) {
      return {.error = "deferred_user_decisions question exceeds 2048 bytes"};
    }
    DiscussionUserDecision decision;
    decision.id = trim_sv(item.id());
    if (!decision.id.empty() && !is_valid_discussion_identifier(decision.id)) {
      return {.error =
                  "deferred_user_decisions id must be <= 128 bytes with no control characters"};
    }
    decision.question = std::move(*question);
    for (std::string const& opt : item.options()) {
      if (std::optional<std::string> trimmed = non_empty_trimmed(opt); trimmed.has_value()) {
        if (decision.options.size() >= MAX_OPTIONS_PER_USER_DECISION) {
          return {.error = "deferred_user_decisions item exceeds maximum of 16 options"};
        }
        if (trimmed->size() > MAX_USER_DECISION_OPTION_BYTES) {
          return {.error = "deferred_user_decisions option exceeds 2048 bytes"};
        }
        decision.options.push_back(std::move(*trimmed));
      }
    }
    decision.recommendation = trim_sv(item.recommendation());
    if (decision.recommendation.size() > MAX_USER_DECISION_OPTION_BYTES) {
      return {.error = "deferred_user_decisions recommendation exceeds 2048 bytes"};
    }
    payload.deferred_user_decisions.push_back(std::move(decision));
  }

  std::set<std::string> seen_point_ids;
  auto parse_point = [&](discussion_wire::DiscussionDecisionPointWire const& wire_point,
                         bool const is_new_point,
                         std::vector<DiscussionDecisionPoint>& dest) -> std::optional<std::string> {
    std::string const id = trim_sv(wire_point.point_id());
    if (!is_valid_discussion_identifier(id)) {
      return "decision point requires a valid point_id";
    }
    if (!seen_point_ids.insert(id).second) {
      return "duplicate decision point_id '" + id + "' in turn payload";
    }
    std::uint32_t const revision =
        wire_point.revision() == 0U && is_new_point ? 1U : wire_point.revision();
    if (revision == 0U) {
      return "decision point '" + id + "' requires revision >= 1";
    }
    if (revision == std::numeric_limits<std::uint32_t>::max()) {
      return "decision point '" + id + "' revision exceeds supported range";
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

  std::set<std::string> seen_stance_points;
  for (discussion_wire::DiscussionPointStanceWire const& wire_stance : wire.point_stances()) {
    std::string const point_id = trim_sv(wire_stance.point_id());
    if (!is_valid_discussion_identifier(point_id)) {
      return {.error = "point_stances entry requires a valid point_id"};
    }
    if (!seen_stance_points.insert(point_id).second) {
      return {.error = "duplicate point_stances entry for point_id '" + point_id + "'"};
    }
    if (wire_stance.revision() == 0U) {
      return {.error = "point_stances entry for '" + point_id + "' requires revision >= 1"};
    }
    if (wire_stance.revision() == std::numeric_limits<std::uint32_t>::max()) {
      return {.error =
                  "point_stances entry for '" + point_id + "' revision exceeds supported range"};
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
        .brief_revision = 0U,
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
    std::optional<std::string> attribution = non_empty_trimmed(wire_item.attribution());
    std::optional<std::string> summary = non_empty_trimmed(wire_item.summary());
    if (!title.has_value() || !attribution.has_value() || !summary.has_value()) {
      return {.error = "trail item requires non-empty title, attribution, and summary"};
    }
    DiscussionTrailItem item{
        .title = std::move(*title),
        .attribution = std::move(*attribution),
        .summary = std::move(*summary),
        .source_turns = {},
    };
    for (std::uint32_t const src : wire_item.source_turns()) {
      if (src == 0U || (turn_number > 0U && src > turn_number)) {
        return {.error = "trail item '" + item.title + "' cites invalid source turn " +
                         std::to_string(src)};
      }
      item.source_turns.push_back(src);
    }
    payload.trail.push_back(std::move(item));
  }

  return {.payload = std::move(payload), .error = std::nullopt};
}

namespace {

std::string compact_progress_text(std::string_view const raw, std::size_t const max_chars = 120U) {
  std::string out;
  out.reserve(std::min(raw.size(), max_chars + 3U));
  bool prev_space = true;
  for (char const ch : raw) {
    auto const uch = static_cast<unsigned char>(ch);
    if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
      if (!prev_space && !out.empty()) {
        out.push_back(' ');
        prev_space = true;
      }
      continue;
    }
    if (uch < 0x20U || uch == 0x7fU) {
      continue;
    }
    if (out.size() >= max_chars) {
      while (!out.empty() && out.back() == ' ') {
        out.pop_back();
      }
      // Trim trailing incomplete UTF-8 continuation bytes.
      while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xc0U) == 0x80U) {
        out.pop_back();
      }
      if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xc0U) == 0xc0U) {
        out.pop_back();
      }
      out.append("...");
      return out;
    }
    out.push_back(ch);
    prev_space = false;
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

std::string short_path_hint(std::string_view const raw_path) {
  std::string_view path = raw_path;
  while (path.size() > 1U && path.back() == '/') {
    path.remove_suffix(1U);
  }
  std::size_t const last_slash = path.rfind('/');
  if (last_slash == std::string_view::npos || last_slash == 0U) {
    return compact_progress_text(path, 80U);
  }
  std::size_t const prev_slash = path.rfind('/', last_slash - 1U);
  std::string_view const tail =
      prev_slash == std::string_view::npos ? path : path.substr(prev_slash + 1U);
  return compact_progress_text(tail, 80U);
}

std::string strip_codex_shell_wrapper(std::string_view const raw_command) {
  std::string_view cmd = raw_command;
  // Codex executes commands as e.g. `/run/current-system/sw/bin/zsh -lc 'rg -n foo'`
  for (std::string_view const marker : {" -lc ", " -c "}) {
    std::size_t const pos = cmd.find(marker);
    if (pos != std::string_view::npos) {
      std::string_view inner = cmd.substr(pos + marker.size());
      while (!inner.empty() && inner.front() == ' ') {
        inner.remove_prefix(1U);
      }
      if (inner.size() >= 2U && ((inner.front() == '\'' && inner.back() == '\'') ||
                                 (inner.front() == '"' && inner.back() == '"'))) {
        inner = inner.substr(1U, inner.size() - 2U);
      }
      cmd = inner;
      break;
    }
  }
  return compact_progress_text(cmd, 100U);
}

}  // namespace

std::optional<DiscussionLiveProgressUpdate> parse_provider_progress_line(
    AgentProvider const provider, std::string_view const line) {
  std::string const trimmed = trim_sv(line);
  if (trimmed.empty() || trimmed.front() != '{') {
    return std::nullopt;
  }

  google::protobuf::json::ParseOptions parse_options;
  parse_options.ignore_unknown_fields = true;

  if (provider == AgentProvider::ANTIGRAVITY) {
    discussion_wire::AgyEnvelopeWire envelope;
    if (!google::protobuf::json::JsonStringToMessage(trimmed, &envelope, parse_options).ok()) {
      return std::nullopt;
    }
    if (envelope.event() == "init") {
      return DiscussionLiveProgressUpdate{.summary = "Session initialized",
                                          .counts_as_step = false};
    }
    if (envelope.event() == "step_update" && envelope.has_step_update()) {
      discussion_wire::AgyStepUpdateWire const& update = envelope.step_update();
      std::string const step_type = lowercase_ascii(update.step_type());
      std::string const state = uppercase_ascii(update.state());
      if (step_type == "tool" && state == "ACTIVE") {
        std::string tool_name = update.tool_name();
        if (tool_name.empty() && update.has_tool_info()) {
          tool_name = update.tool_info().name();
        }
        if (tool_name.empty()) {
          tool_name = "tool";
        }
        std::string detail;
        if (update.has_tool_info() && update.tool_info().has_parameters()) {
          discussion_wire::AgyStepToolParamsWire const& params = update.tool_info().parameters();
          if (!params.command_line().empty()) {
            detail = compact_progress_text(params.command_line(), 90U);
          } else if (!params.command().empty()) {
            detail = compact_progress_text(params.command(), 90U);
          } else if (!params.absolute_path().empty()) {
            detail = short_path_hint(params.absolute_path());
          } else if (!params.path().empty()) {
            detail = short_path_hint(params.path());
          } else if (!params.file_path().empty()) {
            detail = short_path_hint(params.file_path());
          } else if (!params.lower_path().empty()) {
            detail = short_path_hint(params.lower_path());
          } else if (!params.directory_path().empty()) {
            detail = short_path_hint(params.directory_path());
          } else if (!params.search_path().empty()) {
            detail = short_path_hint(params.search_path());
          } else if (!params.query().empty()) {
            detail = "\"" + compact_progress_text(params.query(), 70U) + "\"";
          } else if (!params.lower_query().empty()) {
            detail = "\"" + compact_progress_text(params.lower_query(), 70U) + "\"";
          } else if (!params.pattern().empty()) {
            detail = "\"" + compact_progress_text(params.pattern(), 70U) + "\"";
          } else if (!params.lower_pattern().empty()) {
            detail = "\"" + compact_progress_text(params.lower_pattern(), 70U) + "\"";
          }
        }
        std::string summary = detail.empty()
                                  ? compact_progress_text(tool_name, 60U)
                                  : compact_progress_text(tool_name, 40U) + ": " + detail;
        return DiscussionLiveProgressUpdate{.summary = std::move(summary), .counts_as_step = true};
      }
      if (step_type == "agent_response" && state == "ACTIVE") {
        return DiscussionLiveProgressUpdate{.summary = "Drafting response...",
                                            .counts_as_step = false};
      }
    }
    return std::nullopt;
  }

  if (provider == AgentProvider::CODEX) {
    discussion_wire::CodexJsonlEventWire event;
    if (!google::protobuf::json::JsonStringToMessage(trimmed, &event, parse_options).ok()) {
      return std::nullopt;
    }
    if (event.type() == "thread.started" || event.type() == "turn.started") {
      return DiscussionLiveProgressUpdate{.summary = "Thinking...", .counts_as_step = false};
    }
    if (event.type() == "item.started" && event.has_item()) {
      std::string const item_type = lowercase_ascii(event.item().type());
      if (item_type == "command_execution") {
        std::string const cmd = strip_codex_shell_wrapper(event.item().command());
        return DiscussionLiveProgressUpdate{
            .summary = cmd.empty() ? "Running command..." : "run: " + cmd,
            .counts_as_step = true,
        };
      }
      if (item_type == "reasoning") {
        return DiscussionLiveProgressUpdate{.summary = "Reasoning...", .counts_as_step = false};
      }
      if (!item_type.empty() && item_type != "agent_message") {
        return DiscussionLiveProgressUpdate{
            .summary = "Running " + compact_progress_text(item_type, 60U) + "...",
            .counts_as_step = true,
        };
      }
    }
    if (event.type() == "item.completed" && event.has_item()) {
      std::string const item_type = lowercase_ascii(event.item().type());
      if (item_type == "agent_message") {
        std::string const phase = lowercase_ascii(event.item().phase());
        if (phase == "final_answer") {
          return DiscussionLiveProgressUpdate{.summary = "Finalizing response...",
                                              .counts_as_step = false};
        }
        std::string const note = compact_progress_text(event.item().text(), 110U);
        if (!note.empty()) {
          return DiscussionLiveProgressUpdate{.summary = note, .counts_as_step = true};
        }
      }
      if (item_type == "reasoning") {
        std::string const note = compact_progress_text(event.item().text(), 110U);
        if (!note.empty()) {
          return DiscussionLiveProgressUpdate{.summary = note, .counts_as_step = false};
        }
      }
    }
    return std::nullopt;
  }

  return std::nullopt;
}

std::string extract_prose_before_terminal_fence(std::string_view const response_text) {
  std::size_t last_open_start = std::string_view::npos;
  bool in_fence = false;
  bool last_fence_is_json = false;
  std::size_t last_close_end = 0U;

  std::size_t pos = 0U;
  while (pos < response_text.size()) {
    std::size_t const line_start = pos;
    std::size_t const line_end = response_text.find('\n', pos);
    std::size_t const next_pos =
        line_end == std::string_view::npos ? response_text.size() : line_end + 1U;
    std::string const trimmed_line =
        trim_sv(response_text.substr(line_start, next_pos - line_start));
    if (!in_fence) {
      if (trimmed_line.starts_with("```")) {
        in_fence = true;
        last_open_start = line_start;
        last_fence_is_json = is_json_fence_tag(trimmed_line.substr(3U));
      }
    } else if (trimmed_line == "```") {
      in_fence = false;
      last_close_end = next_pos;
    }
    pos = next_pos;
  }

  if (last_open_start != std::string_view::npos && last_fence_is_json) {
    if (in_fence || trim_sv(response_text.substr(last_close_end)).empty()) {
      return trim_sv(response_text.substr(0U, last_open_start));
    }
  }
  std::string trimmed = trim_sv(response_text);
  if (trimmed.starts_with('{') && trimmed.ends_with('}')) {
    return {};
  }
  return trimmed;
}

}  // namespace moe::parent
