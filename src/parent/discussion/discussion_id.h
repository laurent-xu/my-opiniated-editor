#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>

namespace moe::parent {

class DiscussionTimestamp {
 public:
  using Value = std::int64_t;

  explicit constexpr DiscussionTimestamp(Value const milliseconds_since_epoch)
      : raw_value(milliseconds_since_epoch) {}

  [[nodiscard]] constexpr Value milliseconds_since_epoch() const noexcept { return raw_value; }

  [[nodiscard]] friend constexpr auto operator<=>(DiscussionTimestamp const& lhs,
                                                  DiscussionTimestamp const& rhs) = default;

 private:
  Value raw_value;
};

class DiscussionId {
 public:
  explicit DiscussionId(std::string value);

  [[nodiscard]] std::string const& value() const noexcept { return raw_value; }

  [[nodiscard]] friend auto operator<=>(DiscussionId const& lhs, DiscussionId const& rhs) = default;

 private:
  std::string raw_value;
};

class CheckpointId {
 public:
  explicit CheckpointId(std::string value);

  [[nodiscard]] std::string const& value() const noexcept { return raw_value; }

  [[nodiscard]] friend auto operator<=>(CheckpointId const& lhs, CheckpointId const& rhs) = default;

 private:
  std::string raw_value;
};

class SnapshotFingerprint {
 public:
  explicit SnapshotFingerprint(std::string value);

  [[nodiscard]] std::string const& value() const noexcept { return raw_value; }

  [[nodiscard]] friend auto operator<=>(SnapshotFingerprint const& lhs,
                                        SnapshotFingerprint const& rhs) = default;

 private:
  std::string raw_value;
};

class DecisionPointId {
 public:
  explicit DecisionPointId(std::string value);

  [[nodiscard]] std::string const& value() const noexcept { return raw_value; }

  [[nodiscard]] friend auto operator<=>(DecisionPointId const& lhs,
                                        DecisionPointId const& rhs) = default;

 private:
  std::string raw_value;
};

[[nodiscard]] bool is_valid_discussion_identifier(std::string_view value) noexcept;

}  // namespace moe::parent
