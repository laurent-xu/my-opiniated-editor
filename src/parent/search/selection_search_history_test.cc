#include "src/parent/search/selection_search_history.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "gtest/gtest.h"

namespace {

std::filesystem::path test_store_path(std::string const& suffix) {
  return std::filesystem::temp_directory_path() /
         ("moe-search-history-" + suffix + "-" + std::to_string(::getpid()) + ".pb");
}

TEST(SelectionSearchHistoryTest, DeduplicatesPersistsAndRespectsMaxEntries) {
  std::filesystem::path const store = test_store_path("basic");
  std::error_code ec;
  std::filesystem::remove(store, ec);

  {
    moe::parent::SelectionSearchHistory history =
        moe::parent::SelectionSearchHistory::load_or_recover(store, 3U);
    EXPECT_TRUE(history.record("alpha"));
    EXPECT_TRUE(history.record("beta\ngamma\n"));
    EXPECT_TRUE(history.record("delta"));
    EXPECT_TRUE(history.record("alpha"));
    EXPECT_FALSE(history.record("alpha"));
    EXPECT_FALSE(history.record(""));
    EXPECT_EQ(history.entries(), (std::vector<std::string>{"alpha", "delta", "beta\ngamma"}));

    EXPECT_TRUE(history.record("epsilon"));
    EXPECT_EQ(history.entries(), (std::vector<std::string>{"epsilon", "alpha", "delta"}));
  }

  moe::parent::SelectionSearchHistory reloaded =
      moe::parent::SelectionSearchHistory::load_or_recover(store, 3U);
  EXPECT_EQ(reloaded.entries(), (std::vector<std::string>{"epsilon", "alpha", "delta"}));
  EXPECT_EQ(reloaded.entry_at(1U), std::optional<std::string>("alpha"));
  EXPECT_EQ(reloaded.entry_at(99U), std::nullopt);

  std::filesystem::remove(store, ec);
}

TEST(SelectionSearchHistoryTest, RecoversFromCorruptFile) {
  std::filesystem::path const store = test_store_path("corrupt");
  std::filesystem::path backup = store;
  backup += ".corrupt";
  std::error_code ec;
  std::filesystem::remove(store, ec);
  std::filesystem::remove(backup, ec);

  {
    std::ofstream out(store, std::ios::binary);
    out << "\xff\xff\xffnot-a-valid-proto";
  }

  moe::parent::SelectionSearchHistory history =
      moe::parent::SelectionSearchHistory::load_or_recover(store);
  EXPECT_TRUE(history.entries().empty());
  EXPECT_TRUE(std::filesystem::exists(backup));
  EXPECT_TRUE(history.record("recovered"));
  EXPECT_EQ(history.entries(), (std::vector<std::string>{"recovered"}));

  std::filesystem::remove(store, ec);
  std::filesystem::remove(backup, ec);
}

}  // namespace
