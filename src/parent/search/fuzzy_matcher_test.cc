#include "src/parent/search/fuzzy_matcher.h"

#include <gtest/gtest.h>

namespace moe::parent {
namespace {

TEST(FuzzyMatcherTest, MatchesSubsequencesAndRanksBasenameAndBoundariesHigher) {
  std::optional<int> const exact =
      fuzzy_match_path_score("ws_par", "src/parent/workspace_parent.cc");
  std::optional<int> const loose =
      fuzzy_match_path_score("ws_par", "src/work/some_dir/path_a_r.txt");
  std::optional<int> const miss = fuzzy_match_path_score("zzz", "src/parent/workspace_parent.cc");

  EXPECT_FALSE(miss.has_value());
  if (!exact.has_value() || !loose.has_value()) {
    FAIL() << "expected both fuzzy queries to match";
    return;
  }
  EXPECT_GT(*exact, *loose);
}

TEST(FuzzyMatcherTest, EmptyQueryMatchesWithZeroScore) {
  EXPECT_EQ(fuzzy_match_path_score("", "any/file.cc"), 0);
}

}  // namespace
}  // namespace moe::parent
