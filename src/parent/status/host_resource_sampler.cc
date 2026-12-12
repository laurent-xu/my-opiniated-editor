#include "src/parent/status/host_resource_sampler.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace moe::parent {
namespace {

bool is_horizontal_space(char const ch) noexcept { return ch == ' ' || ch == '\t'; }

std::string_view trim_leading_horizontal_space(std::string_view text) noexcept {
  while (!text.empty() && is_horizontal_space(text.front())) {
    text.remove_prefix(1U);
  }
  return text;
}

std::optional<std::uint64_t> parse_leading_uint64(std::string_view& text) noexcept {
  text = trim_leading_horizontal_space(text);
  if (text.empty()) {
    return std::nullopt;
  }
  std::uint64_t value = 0U;
  std::from_chars_result const result =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr == text.data()) {
    return std::nullopt;
  }
  text.remove_prefix(static_cast<std::size_t>(result.ptr - text.data()));
  return value;
}

std::optional<UsagePercent> rounded_usage_percent(std::uint64_t const used,
                                                  std::uint64_t const total) noexcept {
  if (total == 0U) {
    return std::nullopt;
  }
  double const ratio = static_cast<double>(used) / static_cast<double>(total);
  long const rounded = std::lround(ratio * 100.0);
  int const clamped =
      static_cast<int>(std::clamp<long>(rounded, UsagePercent::MIN_VALUE, UsagePercent::MAX_VALUE));
  return UsagePercent::from_int(clamped);
}

std::optional<std::string> read_text_file(std::filesystem::path const& path) {
  std::ifstream stream(path, std::ios::in | std::ios::binary);
  if (!stream.is_open()) {
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

}  // namespace

std::optional<CpuTickSnapshot> parse_proc_stat_cpu(std::string_view const contents) {
  std::size_t line_start = 0U;
  while (line_start < contents.size()) {
    std::size_t const line_end = contents.find('\n', line_start);
    std::string_view line = line_end == std::string_view::npos
                                ? contents.substr(line_start)
                                : contents.substr(line_start, line_end - line_start);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1U);
    }
    if (line.size() >= 4U && line.starts_with("cpu") && is_horizontal_space(line[3U])) {
      std::string_view rest = line.substr(3U);
      // Linux /proc/stat columns: user, nice, system, idle, iowait, irq, softirq, steal.
      // guest and guest_nice are already accounted in user and nice.
      std::array<std::uint64_t, 8U> fields{};
      std::size_t count = 0U;
      while (count < fields.size()) {
        std::optional<std::uint64_t> const parsed = parse_leading_uint64(rest);
        if (!parsed.has_value()) {
          break;
        }
        fields[count] = *parsed;
        ++count;
      }
      if (count < 4U) {
        return std::nullopt;
      }
      std::uint64_t total = 0U;
      for (std::size_t index = 0U; index < count; ++index) {
        total += fields[index];
      }
      std::uint64_t const idle = fields[3U] + (count >= 5U ? fields[4U] : 0U);
      return CpuTickSnapshot{.total_ticks = total, .idle_ticks = idle};
    }
    if (line_end == std::string_view::npos) {
      break;
    }
    line_start = line_end + 1U;
  }
  return std::nullopt;
}

std::optional<UsagePercent> compute_cpu_usage_percent(CpuTickDelta const& delta) {
  if (delta.current.total_ticks <= delta.previous.total_ticks ||
      delta.current.idle_ticks < delta.previous.idle_ticks) {
    return std::nullopt;
  }
  std::uint64_t const delta_total = delta.current.total_ticks - delta.previous.total_ticks;
  std::uint64_t const delta_idle = delta.current.idle_ticks - delta.previous.idle_ticks;
  std::uint64_t const delta_busy = delta_total > delta_idle ? delta_total - delta_idle : 0U;
  return rounded_usage_percent(delta_busy, delta_total);
}

std::optional<UsagePercent> parse_proc_meminfo_usage_percent(std::string_view const contents) {
  std::optional<std::uint64_t> mem_total;
  std::optional<std::uint64_t> mem_available;
  std::optional<std::uint64_t> mem_free;
  std::uint64_t buffers = 0U;
  std::uint64_t cached = 0U;

  std::size_t line_start = 0U;
  while (line_start < contents.size()) {
    std::size_t const line_end = contents.find('\n', line_start);
    std::string_view line = line_end == std::string_view::npos
                                ? contents.substr(line_start)
                                : contents.substr(line_start, line_end - line_start);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1U);
    }
    std::size_t const colon = line.find(':');
    if (colon != std::string_view::npos) {
      std::string_view const key = line.substr(0U, colon);
      std::string_view value_part = line.substr(colon + 1U);
      if (key == "MemTotal") {
        mem_total = parse_leading_uint64(value_part);
      } else if (key == "MemAvailable") {
        mem_available = parse_leading_uint64(value_part);
      } else if (key == "MemFree") {
        mem_free = parse_leading_uint64(value_part);
      } else if (key == "Buffers") {
        if (std::optional<std::uint64_t> const parsed = parse_leading_uint64(value_part);
            parsed.has_value()) {
          buffers = *parsed;
        }
      } else if (key == "Cached") {
        if (std::optional<std::uint64_t> const parsed = parse_leading_uint64(value_part);
            parsed.has_value()) {
          cached = *parsed;
        }
      }
    }
    if (line_end == std::string_view::npos) {
      break;
    }
    line_start = line_end + 1U;
  }

  if (!mem_total.has_value() || *mem_total == 0U) {
    return std::nullopt;
  }
  std::optional<std::uint64_t> available = mem_available;
  if (!available.has_value() && mem_free.has_value()) {
    available = *mem_free + buffers + cached;
  }
  if (!available.has_value()) {
    return std::nullopt;
  }
  std::uint64_t const used = *mem_total > *available ? *mem_total - *available : 0U;
  return rounded_usage_percent(used, *mem_total);
}

HostResourceSampler::HostResourceSampler(HostResourcePaths paths) : paths(std::move(paths)) {}

HostResourcesStatus HostResourceSampler::sample() {
  if (std::optional<std::string> const stat_text = read_text_file(paths.proc_stat);
      stat_text.has_value()) {
    if (std::optional<CpuTickSnapshot> const current_cpu = parse_proc_stat_cpu(*stat_text);
        current_cpu.has_value()) {
      if (previous_cpu_snapshot.has_value()) {
        if (std::optional<UsagePercent> const percent = compute_cpu_usage_percent(
                CpuTickDelta{.previous = *previous_cpu_snapshot, .current = *current_cpu});
            percent.has_value()) {
          latest_usage.cpu_percent = *percent;
        }
      }
      previous_cpu_snapshot = *current_cpu;
    }
  }

  if (std::optional<std::string> const meminfo_text = read_text_file(paths.proc_meminfo);
      meminfo_text.has_value()) {
    if (std::optional<UsagePercent> const memory = parse_proc_meminfo_usage_percent(*meminfo_text);
        memory.has_value()) {
      latest_usage.memory_percent = *memory;
    }
  }

  return latest_usage;
}

}  // namespace moe::parent
