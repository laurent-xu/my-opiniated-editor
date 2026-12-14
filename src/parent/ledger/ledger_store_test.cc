#include "src/parent/ledger/ledger_store.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include "src/parent/ledger/ledger_store.pb.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

std::filesystem::path unique_test_dir(std::string const& name) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / ("ledger_store_" + name);
  std::filesystem::remove_all(root);
  return root;
}

LedgerPriorityScore must_score(int const value) {
  std::optional<LedgerPriorityScore> const parsed = LedgerPriorityScore::from_int(value);
  if (!parsed.has_value()) {
    throw std::invalid_argument("unexpected invalid test priority score");
  }
  return *parsed;
}

TEST(LedgerStoreTest, LoadEmptyReturnsDefaultSnapshot) {
  LedgerStore const store(unique_test_dir("empty"));
  LedgerStoreSnapshot const snapshot = store.load();
  EXPECT_EQ(snapshot.next_item_id, 1U);
  EXPECT_EQ(snapshot.revision, 0U);
  EXPECT_TRUE(snapshot.items.empty());
  EXPECT_FALSE(store.signature().exists);
}

TEST(LedgerStoreTest, RoundTripPreservesAllFields) {
  LedgerStore const store(unique_test_dir("roundtrip"));
  LedgerStoreSnapshot original;
  original.next_item_id = 7U;
  original.revision = 4U;
  original.items.push_back(LedgerItem{
      .id = LedgerItemId("ldg-6"),
      .title = "Add keyboard shortcut for ledger",
      .details = "Line 1\nLine 2",
      .repository_root = "/tmp/example-repo",
      .suggested_branch = "feat/ledger-shortcut",
      .tags = {"ux", "ledger"},
      .created_by = "agy",
      .status = LedgerItemStatus::IN_PROGRESS,
      .created_at_ms = 1000,
      .updated_at_ms = 2000,
      .dispatched_at_ms = 1900,
      .dispatch_mode = LedgerDispatchMode::MULTI_AGENT_DISCUSSION,
      .dispatched_provider = "discussion",
      .linked_tray_key = "worktree:/tmp/example-repo/feat-ledger",
      .linked_session_id = "agent-12",
      .linked_discussion_id = "disc-3",
      .priority_scores =
          {
              {"claude-opus-4-6", must_score(100)},
              {"gpt-5.4", must_score(85)},
              {"human", must_score(0)},
          },
  });

  {
    LedgerStore::ScopedLock const lock = store.lock_exclusive();
    store.save(original);
  }
  EXPECT_TRUE(store.signature().exists);

  LedgerStoreSnapshot const loaded = store.load();
  EXPECT_EQ(loaded.next_item_id, 7U);
  EXPECT_EQ(loaded.revision, 4U);
  ASSERT_EQ(loaded.items.size(), 1U);
  LedgerItem const& item = loaded.items.front();
  EXPECT_EQ(item.id, LedgerItemId("ldg-6"));
  EXPECT_EQ(item.title, "Add keyboard shortcut for ledger");
  EXPECT_EQ(item.details, "Line 1\nLine 2");
  EXPECT_EQ(item.repository_root, "/tmp/example-repo");
  EXPECT_EQ(item.suggested_branch, "feat/ledger-shortcut");
  EXPECT_EQ(item.tags, (std::vector<std::string>{"ux", "ledger"}));
  EXPECT_EQ(item.created_by, "agy");
  EXPECT_EQ(item.status, LedgerItemStatus::IN_PROGRESS);
  EXPECT_EQ(item.created_at_ms, 1000);
  EXPECT_EQ(item.updated_at_ms, 2000);
  EXPECT_EQ(item.dispatched_at_ms, std::optional<std::int64_t>(1900));
  EXPECT_EQ(item.dispatch_mode,
            std::optional<LedgerDispatchMode>(LedgerDispatchMode::MULTI_AGENT_DISCUSSION));
  EXPECT_EQ(item.dispatched_provider, std::optional<std::string>("discussion"));
  EXPECT_EQ(item.linked_tray_key,
            std::optional<std::string>("worktree:/tmp/example-repo/feat-ledger"));
  EXPECT_EQ(item.linked_session_id, std::optional<std::string>("agent-12"));
  EXPECT_EQ(item.linked_discussion_id, std::optional<std::string>("disc-3"));
  ASSERT_EQ(item.priority_scores.size(), 3U);
  EXPECT_EQ(item.priority_scores.at("human").value(), 0);
  EXPECT_EQ(item.priority_scores.at("gpt-5.4").value(), 85);
  EXPECT_EQ(item.priority_scores.at("claude-opus-4-6").value(), 100);
}

TEST(LedgerStoreTest, RejectsOutOfRangePersistedPriorityScore) {
  std::filesystem::path const dir = unique_test_dir("invalid_score");
  std::filesystem::create_directories(dir);
  LedgerStore const store(dir);

  persistence::LedgerIndexRecord record;
  record.set_format_version(LedgerStore::FORMAT_VERSION);
  record.set_next_item_id(2U);
  record.set_revision(1U);
  persistence::LedgerItemRecord* const item = record.add_items();
  item->set_id("ldg-1");
  item->set_title("Bad score item");
  item->set_status(persistence::LEDGER_ITEM_STATUS_OPEN);
  persistence::LedgerPriorityScoreRecord* const score = item->add_priority_scores();
  score->set_scorer("human");
  score->set_score(101U);

  std::string serialized;
  ASSERT_TRUE(record.SerializeToString(&serialized));
  std::ofstream out(store.index_path(), std::ios::binary);
  out << serialized;
  out.close();

  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);
}

TEST(LedgerStoreTest, CorruptStoreThrowsOnLoad) {
  std::filesystem::path const dir = unique_test_dir("corrupt");
  std::filesystem::create_directories(dir);
  LedgerStore const store(dir);
  std::ofstream out(store.index_path(), std::ios::binary);
  out << "not-a-valid-protobuf-payload!!!";
  out.close();
  EXPECT_THROW(static_cast<void>(store.load()), std::invalid_argument);
}

}  // namespace
}  // namespace moe::parent
