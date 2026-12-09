#include "src/parent/shell/shell_prompt_tracker.h"

#include <gtest/gtest.h>

#include <string>

namespace moe::parent {
namespace {

TEST(ShellPromptTrackerTest, StripsPromptMarkerAcrossSplitChunksAndTracksReadiness) {
  ShellPromptTracker tracker;
  EXPECT_FALSE(tracker.prompt_ready());

  std::string const full = std::string("hello") + std::string(SHELL_PROMPT_READY_SEQUENCE) + "$ ";
  std::string const part1 = full.substr(0U, 10U);
  std::string const part2 = full.substr(10U);

  std::string const visible1 = tracker.filter_output(part1);
  EXPECT_FALSE(tracker.prompt_ready());
  std::string const visible2 = tracker.filter_output(part2);

  EXPECT_EQ(visible1 + visible2, "hello$ ");
  EXPECT_TRUE(tracker.prompt_ready());
  EXPECT_EQ(tracker.prompt_generation(), 1U);

  tracker.note_input("\x1b[I");
  tracker.note_input("\x1b[O");
  tracker.note_input("\x1b[12;4R");
  tracker.note_input("\x1b[?62;22c");
  tracker.note_input("\x1b]11;rgb:0b0b/0d0d/0e0e\x07");
  EXPECT_TRUE(tracker.prompt_ready());

  tracker.note_input("a");
  EXPECT_FALSE(tracker.prompt_ready());
}

}  // namespace
}  // namespace moe::parent
