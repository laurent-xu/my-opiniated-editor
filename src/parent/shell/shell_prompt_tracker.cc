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

}  // namespace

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
