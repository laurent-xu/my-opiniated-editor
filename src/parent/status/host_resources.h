#pragma once

#include <optional>

namespace moe::parent {

class UsagePercent {
 public:
  static constexpr int MIN_VALUE = 0;
  static constexpr int MAX_VALUE = 100;

  [[nodiscard]] static constexpr std::optional<UsagePercent> from_int(int const value) {
    if (value < MIN_VALUE || value > MAX_VALUE) {
      return std::nullopt;
    }
    return UsagePercent(value);
  }

  [[nodiscard]] constexpr int value() const { return raw_value; }

  [[nodiscard]] friend constexpr bool operator==(UsagePercent const& lhs,
                                                 UsagePercent const& rhs) = default;

 private:
  explicit constexpr UsagePercent(int const value) : raw_value(value) {}

  int raw_value;
};

struct HostResourcesStatus {
  std::optional<UsagePercent> cpu_percent = std::nullopt;
  std::optional<UsagePercent> memory_percent = std::nullopt;

  [[nodiscard]] constexpr bool has_any() const noexcept {
    return cpu_percent.has_value() || memory_percent.has_value();
  }

  [[nodiscard]] friend constexpr bool operator==(HostResourcesStatus const& lhs,
                                                 HostResourcesStatus const& rhs) = default;
};

}  // namespace moe::parent
