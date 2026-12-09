#include "src/parent/agent/osc_program_status_parser.h"

#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace moe::parent {
namespace {

constexpr std::string_view OSC_PREFIX_AFTER_ESC = "]7501;";
constexpr std::size_t MAX_OSC_PAYLOAD_BYTES = 4096U;

std::string_view trim_ascii_spaces(std::string_view value) noexcept {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
    value.remove_suffix(1U);
  }
  return value;
}

std::string lowercase_ascii(std::string_view const value) {
  std::string lowered;
  lowered.reserve(value.size());
  for (unsigned char const ch : value) {
    lowered.push_back(static_cast<char>(std::tolower(ch)));
  }
  return lowered;
}

std::optional<OscProgramState> parse_state(std::string_view const raw) {
  std::string const value = lowercase_ascii(trim_ascii_spaces(raw));
  if (value == "idle") {
    return OscProgramState::IDLE;
  }
  if (value == "working") {
    return OscProgramState::WORKING;
  }
  if (value == "blocked") {
    return OscProgramState::BLOCKED;
  }
  if (value == "done") {
    return OscProgramState::DONE;
  }
  if (value == "error" || value == "failed") {
    return OscProgramState::ERROR;
  }
  if (value == "clear") {
    return OscProgramState::CLEAR;
  }
  return std::nullopt;
}

OscBlockedKind parse_blocked_kind(std::string_view const raw) {
  std::string const value = lowercase_ascii(trim_ascii_spaces(raw));
  if (value == "permission") {
    return OscBlockedKind::PERMISSION;
  }
  if (value == "question") {
    return OscBlockedKind::QUESTION;
  }
  if (value == "auth") {
    return OscBlockedKind::AUTH;
  }
  return OscBlockedKind::OTHER;
}

}  // namespace

std::optional<OscProgramStatusEvent> parse_osc_program_status_payload(
    std::string_view const payload) {
  std::optional<OscProgramState> parsed_state;
  std::optional<OscBlockedKind> parsed_kind;
  std::optional<std::string> parsed_app;

  std::size_t start = 0U;
  while (start <= payload.size()) {
    std::size_t const colon = payload.find(':', start);
    std::string_view const field = colon == std::string_view::npos
                                       ? payload.substr(start)
                                       : payload.substr(start, colon - start);
    std::size_t const equals = field.find('=');
    if (equals != std::string_view::npos) {
      std::string const key = lowercase_ascii(trim_ascii_spaces(field.substr(0U, equals)));
      std::string_view const value = trim_ascii_spaces(field.substr(equals + 1U));
      if (key == "state") {
        parsed_state = parse_state(value);
      } else if (key == "kind") {
        parsed_kind = parse_blocked_kind(value);
      } else if (key == "app" && !value.empty()) {
        parsed_app = lowercase_ascii(value);
      }
    }
    if (colon == std::string_view::npos) {
      break;
    }
    start = colon + 1U;
  }

  if (!parsed_state.has_value()) {
    return std::nullopt;
  }
  if (*parsed_state != OscProgramState::BLOCKED) {
    parsed_kind.reset();
  }
  return OscProgramStatusEvent{
      .state = *parsed_state,
      .blocked_kind = parsed_kind,
      .app = std::move(parsed_app),
  };
}

void OscProgramStatusParser::reset() noexcept {
  scan_state = ScanState::GROUND;
  prefix_matched = 0U;
  payload_buffer.clear();
}

std::vector<OscProgramStatusEvent> OscProgramStatusParser::feed(std::string_view const bytes) {
  std::vector<OscProgramStatusEvent> events;
  for (char const character : bytes) {
    switch (scan_state) {
      case ScanState::GROUND:
        if (character == '\x1b') {
          scan_state = ScanState::ESCAPE;
        }
        break;
      case ScanState::ESCAPE:
        if (character == OSC_PREFIX_AFTER_ESC[0]) {
          scan_state = ScanState::PREFIX;
          prefix_matched = 1U;
        } else if (character == '\x1b') {
          scan_state = ScanState::ESCAPE;
        } else {
          scan_state = ScanState::GROUND;
        }
        break;
      case ScanState::PREFIX:
        if (character == OSC_PREFIX_AFTER_ESC[prefix_matched]) {
          ++prefix_matched;
          if (prefix_matched == OSC_PREFIX_AFTER_ESC.size()) {
            scan_state = ScanState::PAYLOAD;
            payload_buffer.clear();
          }
        } else if (character == '\x1b') {
          scan_state = ScanState::ESCAPE;
          prefix_matched = 0U;
        } else {
          reset();
        }
        break;
      case ScanState::PAYLOAD:
        if (character == '\x07') {
          if (std::optional<OscProgramStatusEvent> parsed =
                  parse_osc_program_status_payload(payload_buffer);
              parsed.has_value()) {
            events.push_back(std::move(*parsed));
          }
          reset();
        } else if (character == '\x1b') {
          scan_state = ScanState::PAYLOAD_ESCAPE;
        } else if (character != '\x18' && character != '\x1a' &&
                   payload_buffer.size() < MAX_OSC_PAYLOAD_BYTES) {
          payload_buffer.push_back(character);
        } else {
          // CAN / SUB or oversized payload aborts an in-progress OSC sequence.
          reset();
        }
        break;
      case ScanState::PAYLOAD_ESCAPE:
        if (character == '\\') {
          if (std::optional<OscProgramStatusEvent> parsed =
                  parse_osc_program_status_payload(payload_buffer);
              parsed.has_value()) {
            events.push_back(std::move(*parsed));
          }
          reset();
        } else if (character == OSC_PREFIX_AFTER_ESC[0]) {
          scan_state = ScanState::PREFIX;
          prefix_matched = 1U;
          payload_buffer.clear();
        } else if (character == '\x1b') {
          scan_state = ScanState::ESCAPE;
          payload_buffer.clear();
        } else {
          reset();
        }
        break;
    }
  }
  return events;
}

}  // namespace moe::parent
