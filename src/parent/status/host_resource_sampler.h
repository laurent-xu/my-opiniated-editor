#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

#include "src/parent/status/host_resources.h"

namespace moe::parent {

struct CpuTickSnapshot {
  std::uint64_t total_ticks = 0U;
  std::uint64_t idle_ticks = 0U;

  [[nodiscard]] friend constexpr bool operator==(CpuTickSnapshot const& lhs,
                                                 CpuTickSnapshot const& rhs) = default;
};

struct CpuTickDelta {
  CpuTickSnapshot previous;
  CpuTickSnapshot current;
};

struct HostResourcePaths {
  std::filesystem::path proc_stat = "/proc/stat";
  std::filesystem::path proc_meminfo = "/proc/meminfo";
};

[[nodiscard]] std::optional<CpuTickSnapshot> parse_proc_stat_cpu(std::string_view contents);
[[nodiscard]] std::optional<UsagePercent> compute_cpu_usage_percent(CpuTickDelta const& delta);
[[nodiscard]] std::optional<UsagePercent> parse_proc_meminfo_usage_percent(
    std::string_view contents);

class HostResourceSampler {
 public:
  explicit HostResourceSampler(HostResourcePaths paths = {});

  [[nodiscard]] HostResourcesStatus sample();
  [[nodiscard]] HostResourcesStatus const& latest() const noexcept { return latest_usage; }

 private:
  HostResourcePaths paths;
  std::optional<CpuTickSnapshot> previous_cpu_snapshot;
  HostResourcesStatus latest_usage;
};

}  // namespace moe::parent
