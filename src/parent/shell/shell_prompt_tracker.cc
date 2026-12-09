#include "src/parent/shell/shell_prompt_tracker.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace moe::parent {
namespace {

std::size_t matching_suffix_size(std::string_view const bytes, std::string_view const marker) {
  std::size_t const maximum = std::min(bytes.size(), marker.size() - 1U);
  for (std::size_t size = maximum; size > 0U; --size) {
    if (bytes.substr(bytes.size() - size) == marker.substr(0U, size)) {
      return size;
    }
  }
  return 0U;
}

bool is_ascii_digit(char const character) noexcept { return character >= '0' && character <= '9'; }

// Returns the consumed length of a single terminal query/focus response starting at bytes[0],
// or 0 if bytes does not start with a recognized non-user terminal response sequence.
std::size_t consume_terminal_response(std::string_view const bytes) noexcept {
  if (bytes.size() < 3U || bytes[0] != '\x1b') {
    return 0U;
  }
  if (bytes[1] == '[') {
    // Focus in/out reports: ESC [ I / ESC [ O
    if (bytes[2] == 'I' || bytes[2] == 'O') {
      return 3U;
    }
    // Primary/Secondary Device Attributes replies: ESC [ ? ... c or ESC [ > ... c
    if (bytes[2] == '?' || bytes[2] == '>') {
      std::size_t index = 3U;
      while (index < bytes.size() && (is_ascii_digit(bytes[index]) || bytes[index] == ';')) {
        ++index;
      }
      if (index > 3U && index < bytes.size() && bytes[index] == 'c') {
        return index + 1U;
      }
      return 0U;
    }
    // Cursor Position Report: ESC [ <row> ; <col> R
    std::size_t index = 2U;
    std::size_t const row_start = index;
    while (index < bytes.size() && is_ascii_digit(bytes[index])) {
      ++index;
    }
    if (index > row_start && index < bytes.size() && bytes[index] == ';') {
      ++index;
      std::size_t const col_start = index;
      while (index < bytes.size() && is_ascii_digit(bytes[index])) {
        ++index;
      }
      if (index > col_start && index < bytes.size() && bytes[index] == 'R') {
        return index + 1U;
      }
    }
    return 0U;
  }
  // OSC 10/11/12 color query responses: ESC ] 1[012] ; ... (BEL | ESC \)
  if (bytes[1] == ']' && bytes.size() >= 6U && bytes[2] == '1' &&
      (bytes[3] == '0' || bytes[3] == '1' || bytes[3] == '2') && bytes[4] == ';') {
    for (std::size_t index = 5U; index < bytes.size(); ++index) {
      if (bytes[index] == '\x07') {
        return index + 1U;
      }
      if (bytes[index] == '\x1b' && index + 1U < bytes.size() && bytes[index + 1U] == '\\') {
        return index + 2U;
      }
    }
  }
  return 0U;
}

bool is_terminal_response_only(std::string_view bytes) noexcept {
  if (bytes.empty()) {
    return true;
  }
  while (!bytes.empty()) {
    std::size_t const consumed = consume_terminal_response(bytes);
    if (consumed == 0U) {
      return false;
    }
    bytes.remove_prefix(consumed);
  }
  return true;
}

}  // namespace

void ShellPromptTracker::note_input(std::string_view const bytes) noexcept {
  if (!is_terminal_response_only(bytes)) {
    ready = false;
  }
}

std::string ShellPromptTracker::filter_output(std::string_view const bytes) {
  std::string buffered = std::move(pending_sequence_prefix);
  buffered.append(bytes);
  pending_sequence_prefix.clear();

  std::string visible;
  visible.reserve(buffered.size());
  std::size_t search_start = 0U;
  while (true) {
    std::size_t const marker = buffered.find(SHELL_PROMPT_READY_SEQUENCE, search_start);
    if (marker == std::string::npos) {
      break;
    }
    visible.append(buffered, search_start, marker - search_start);
    search_start = marker + SHELL_PROMPT_READY_SEQUENCE.size();
    ready = true;
    ++generation;
  }

  std::string_view const remainder(buffered.data() + search_start, buffered.size() - search_start);
  std::size_t const pending_size = matching_suffix_size(remainder, SHELL_PROMPT_READY_SEQUENCE);
  visible.append(remainder.substr(0U, remainder.size() - pending_size));
  pending_sequence_prefix.assign(remainder.substr(remainder.size() - pending_size));
  return visible;
}

}  // namespace moe::parent
