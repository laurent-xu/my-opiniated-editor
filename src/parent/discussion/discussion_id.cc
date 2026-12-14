#include "src/parent/discussion/discussion_id.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace moe::parent {
namespace {

std::string validated_identifier(std::string value, char const* const label) {
  if (!is_valid_discussion_identifier(value)) {
    throw std::invalid_argument(std::string(label) +
                                " must be non-empty and contain no control characters");
  }
  return value;
}

}  // namespace

constexpr std::size_t MAX_DISCUSSION_IDENTIFIER_LENGTH = 128U;

bool is_valid_discussion_identifier(std::string_view const value) noexcept {
  if (value.empty() || value.size() > MAX_DISCUSSION_IDENTIFIER_LENGTH) {
    return false;
  }
  return std::ranges::none_of(value, [](char const character) {
    auto const byte = static_cast<unsigned char>(character);
    return byte < 0x20U || byte == 0x7fU;
  });
}

DiscussionId::DiscussionId(std::string value)
    : raw_value(validated_identifier(std::move(value), "discussion id")) {}

CheckpointId::CheckpointId(std::string value)
    : raw_value(validated_identifier(std::move(value), "checkpoint id")) {}

SnapshotFingerprint::SnapshotFingerprint(std::string value)
    : raw_value(validated_identifier(std::move(value), "snapshot fingerprint")) {}

DecisionPointId::DecisionPointId(std::string value)
    : raw_value(validated_identifier(std::move(value), "decision point id")) {}

}  // namespace moe::parent
