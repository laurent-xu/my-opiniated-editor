#include "src/parent/worktree/overlay/worktree_overlay_process.h"

#include <poll.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "gtest/gtest.h"
#include "src/parent/test/support/test_paths.h"

namespace {

using namespace std::chrono_literals;
using moe::parent::test_support::required_environment_path;
using moe::parent::test_support::runfile_path;

bool run_to_completion(moe::parent::WorktreeOverlayProcess& process) {
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    std::optional<moe::base::FileDescriptor> const descriptor = process.file_descriptor();
    if (!descriptor.has_value()) {
      return false;
    }
    pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
    bool read_any = false;
    if (::poll(&readable, 1, 20) == 1 && (readable.revents & POLLIN) != 0) {
      read_any = process.read_process_output();
    }
    if (process.refresh_process_state()) {
      return true;
    }
    if (!read_any) {
      std::this_thread::sleep_for(5ms);
    }
  }
  return false;
}

TEST(WorktreeOverlayProcessTest, SanitizesTranscriptAndRecordsFailedCompletion) {
  moe::parent::WorktreeOverlayProcess process;
  process.start(
      {runfile_path("src/parent/worktree/overlay/worktree_overlay_process_test_helper").string()},
      required_environment_path("TEST_TMPDIR"), {.rows = 7, .cols = 80});

  ASSERT_TRUE(run_to_completion(process));
  EXPECT_EQ(process.transcript_lines(),
            (std::vector<std::string>{"plain red", "caf\xC3!", "partial"}));
  EXPECT_TRUE(process.transcript_line().empty());
  EXPECT_FALSE(process.result_succeeded());
  EXPECT_FALSE(process.file_descriptor().has_value());
}

TEST(WorktreeOverlayProcessTest, StartResetsPreviousParserStateAndExitResult) {
  moe::parent::WorktreeOverlayProcess process;
  process.start({"/bin/sh", "-c", R"(printf 'first\n\033[')"},
                required_environment_path("TEST_TMPDIR"), {.rows = 7, .cols = 80});
  ASSERT_TRUE(run_to_completion(process));
  ASSERT_TRUE(process.result_succeeded());

  process.start({"/bin/sh", "-c", R"(printf 'second\n'; exit 1)"},
                required_environment_path("TEST_TMPDIR"), {.rows = 7, .cols = 80});
  EXPECT_FALSE(process.result_succeeded());
  ASSERT_TRUE(run_to_completion(process));
  EXPECT_EQ(process.transcript_lines(), (std::vector<std::string>{"second"}));
  EXPECT_FALSE(process.result_succeeded());
}

}  // namespace
