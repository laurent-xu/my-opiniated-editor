#include "src/parent/status/host_resource_sampler.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include "gtest/gtest.h"

namespace moe::parent {
namespace {

void write_file_contents(std::filesystem::path const& path, std::string_view const contents) {
  std::ofstream stream(path, std::ios::out | std::ios::trunc | std::ios::binary);
  ASSERT_TRUE(stream.is_open()) << path;
  stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
  ASSERT_TRUE(stream.good()) << path;
}

TEST(HostResourceSamplerTest, ParsesProcStatAggregateCpuLineIgnoringGuestFields) {
  std::string const sample =
      "cpu  100 20 30 500 50 10 5 5 999 888\n"
      "cpu0 50 10 15 250 25 5 2 2 500 444\n";
  EXPECT_EQ(parse_proc_stat_cpu(sample),
            (CpuTickSnapshot{.total_ticks = 720U, .idle_ticks = 550U}));
}

TEST(HostResourceSamplerTest, RejectsMalformedProcStat) {
  EXPECT_FALSE(parse_proc_stat_cpu("").has_value());
  EXPECT_FALSE(parse_proc_stat_cpu("cpu0 1 2 3 4\n").has_value());
  EXPECT_FALSE(parse_proc_stat_cpu("cpu 1 2 3\n").has_value());
}

TEST(HostResourceSamplerTest, ComputesRoundedCpuUsageFromTickDelta) {
  EXPECT_EQ(compute_cpu_usage_percent(CpuTickDelta{
                .previous = {.total_ticks = 1000U, .idle_ticks = 800U},
                .current = {.total_ticks = 1400U, .idle_ticks = 1100U},
            }),
            UsagePercent::from_int(25));

  EXPECT_EQ(compute_cpu_usage_percent(CpuTickDelta{
                .previous = {.total_ticks = 100U, .idle_ticks = 50U},
                .current = {.total_ticks = 200U, .idle_ticks = 50U},
            }),
            UsagePercent::from_int(100));

  EXPECT_FALSE(compute_cpu_usage_percent(CpuTickDelta{
                                             .previous = {.total_ticks = 100U, .idle_ticks = 50U},
                                             .current = {.total_ticks = 100U, .idle_ticks = 50U},
                                         })
                   .has_value());
  EXPECT_FALSE(compute_cpu_usage_percent(CpuTickDelta{
                                             .previous = {.total_ticks = 200U, .idle_ticks = 100U},
                                             .current = {.total_ticks = 150U, .idle_ticks = 90U},
                                         })
                   .has_value());
}

TEST(HostResourceSamplerTest, ParsesProcMeminfoPreferringMemAvailable) {
  std::string const meminfo =
      "MemTotal:       16000000 kB\n"
      "MemFree:         2000000 kB\n"
      "MemAvailable:    6000000 kB\n"
      "Buffers:          500000 kB\n"
      "Cached:          3500000 kB\n";
  // (16000000 - 6000000) / 16000000 = 62.5% -> rounds to 63%
  EXPECT_EQ(parse_proc_meminfo_usage_percent(meminfo), UsagePercent::from_int(63));
}

TEST(HostResourceSamplerTest, FallsBackToFreeBuffersCachedWhenMemAvailableMissing) {
  std::string const meminfo =
      "MemTotal:       10000 kB\n"
      "MemFree:         2000 kB\n"
      "Buffers:         1000 kB\n"
      "Cached:          3000 kB\n";
  // available = 6000, used = 4000 -> 40%
  EXPECT_EQ(parse_proc_meminfo_usage_percent(meminfo), UsagePercent::from_int(40));
}

TEST(HostResourceSamplerTest, RejectsInvalidMeminfo) {
  EXPECT_FALSE(parse_proc_meminfo_usage_percent("").has_value());
  EXPECT_FALSE(
      parse_proc_meminfo_usage_percent("MemTotal: 0 kB\nMemAvailable: 0 kB\n").has_value());
  EXPECT_FALSE(parse_proc_meminfo_usage_percent("MemTotal: 1000 kB\n").has_value());
}

TEST(HostResourceSamplerTest, SamplesSyntheticProcFilesAcrossTicks) {
  char const* const tmpdir = std::getenv("TEST_TMPDIR");
  ASSERT_NE(tmpdir, nullptr);
  std::filesystem::path const dir = std::filesystem::path(tmpdir) / "host_resource_sampler_test";
  std::filesystem::create_directories(dir);
  std::filesystem::path const stat_file = dir / "stat";
  std::filesystem::path const meminfo_file = dir / "meminfo";

  write_file_contents(stat_file, "cpu  100 0 100 800 0 0 0 0\n");
  write_file_contents(meminfo_file, "MemTotal: 1000 kB\nMemAvailable: 250 kB\n");

  HostResourceSampler sampler(HostResourcePaths{
      .proc_stat = stat_file,
      .proc_meminfo = meminfo_file,
  });

  HostResourcesStatus const first = sampler.sample();
  EXPECT_EQ(first.cpu_percent, std::nullopt);
  EXPECT_EQ(first.memory_percent, UsagePercent::from_int(75));

  write_file_contents(stat_file, "cpu  130 0 110 860 0 0 0 0\n");
  write_file_contents(meminfo_file, "MemTotal: 1000 kB\nMemAvailable: 500 kB\n");

  HostResourcesStatus const second = sampler.sample();
  // delta_total = 100, delta_idle = 60 -> 40% busy
  EXPECT_EQ(second.cpu_percent, UsagePercent::from_int(40));
  EXPECT_EQ(second.memory_percent, UsagePercent::from_int(50));

  // If ticks do not advance between polls, retain the previous CPU percentage.
  HostResourcesStatus const third = sampler.sample();
  EXPECT_EQ(third.cpu_percent, UsagePercent::from_int(40));
}

TEST(HostResourceSamplerTest, MissingFilesReturnEmptyUsageWithoutThrowing) {
  HostResourceSampler sampler(HostResourcePaths{
      .proc_stat = "/nonexistent/moe/proc/stat",
      .proc_meminfo = "/nonexistent/moe/proc/meminfo",
  });
  HostResourcesStatus const usage = sampler.sample();
  EXPECT_FALSE(usage.has_any());
}

}  // namespace
}  // namespace moe::parent
