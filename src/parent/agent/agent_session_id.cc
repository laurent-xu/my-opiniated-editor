#include "src/parent/agent/agent_session_id.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace moe::parent {
namespace {

std::string validated_identifier(std::string value, char const* const label) {
  if (!is_valid_agent_identifier(value)) {
    throw std::invalid_argument(std::string(label) +
                                " must be non-empty and contain no control characters");
  }
  return value;
}

}  // namespace

bool is_valid_agent_identifier(std::string_view const value) noexcept {
  if (value.empty()) {
    return false;
  }
  return std::ranges::none_of(value, [](char const character) {
    auto const byte = static_cast<unsigned char>(character);
    return byte < 0x20U || byte == 0x7fU;
  });
}

std::optional<std::string> sanitize_agent_prompt_snippet(std::string_view const raw) {
  constexpr std::size_t MAX_CODEPOINTS = 56U;
  std::string collapsed;
  collapsed.reserve(std::min(raw.size(), (MAX_CODEPOINTS * 4U) + 4U));
  bool pending_space = false;
  std::size_t codepoints = 0U;
  bool truncated = false;

  for (std::size_t index = 0U; index < raw.size();) {
    auto const byte = static_cast<unsigned char>(raw[index]);
    if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r' || byte == '\v' ||
        byte == '\f') {
      if (!collapsed.empty()) {
        pending_space = true;
      }
      ++index;
      continue;
    }
    if (byte < 0x20U || byte == 0x7fU) {
      ++index;
      continue;
    }

    // Determine UTF-8 sequence length so truncation never splits a multi-byte character.
    std::size_t seq_len = 1U;
    if ((byte & 0xe0U) == 0xc0U) {
      seq_len = 2U;
    } else if ((byte & 0xf0U) == 0xe0U) {
      seq_len = 3U;
    } else if ((byte & 0xf8U) == 0xf0U) {
      seq_len = 4U;
    }
    if (index + seq_len > raw.size()) {
      seq_len = raw.size() - index;
    }

    std::size_t const needed = pending_space ? 2U : 1U;
    if (codepoints + needed > MAX_CODEPOINTS) {
      truncated = true;
      break;
    }
    if (pending_space) {
      collapsed.push_back(' ');
      ++codepoints;
      pending_space = false;
    }
    collapsed.append(raw.substr(index, seq_len));
    ++codepoints;
    index += seq_len;
  }

  if (collapsed.empty()) {
    return std::nullopt;
  }
  if (truncated) {
    collapsed.append("...");
  }
  return collapsed;
}

AgentSessionId::AgentSessionId(std::string value)
    : raw_value(validated_identifier(std::move(value), "agent session id")) {}

ProviderSessionId::ProviderSessionId(std::string value)
    : raw_value(validated_identifier(std::move(value), "provider session id")) {}

}  // namespace moe::parent
