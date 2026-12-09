#include "src/parent/agent/agent_session_id.h"

#include <algorithm>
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

AgentSessionId::AgentSessionId(std::string value)
    : raw_value(validated_identifier(std::move(value), "agent session id")) {}

ProviderSessionId::ProviderSessionId(std::string value)
    : raw_value(validated_identifier(std::move(value), "provider session id")) {}

}  // namespace moe::parent
