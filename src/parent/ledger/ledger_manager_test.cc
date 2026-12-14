#include "src/parent/ledger/ledger_manager.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

std::filesystem::path unique_test_dir(std::string const& name) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / ("ledger_manager_" + name);
  std::filesystem::remove_all(root);
  return root;
}

TEST(LedgerManagerTest, AddUpdateDispatchAndStatusLifecycle) {
  std::filesystem::path const dir = unique_test_dir("lifecycle");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const added = manager.add(
      LedgerAddRequest{
          .title = "  Support   background\ntrays  ",
          .details = "  Allow agents to spawn worktrees without stealing focus.  ",
          .repository_root = "",
          .suggested_branch = "",
          .tags = {"agents", "trays", "agents", "  "},
          .created_by = "codex",
      },
      1000);
  ASSERT_TRUE(added.ok);
  if (!added.item.has_value()) {
    FAIL() << "expected added ledger item";
    return;
  }
  EXPECT_EQ(added.item->id, LedgerItemId("ldg-1"));
  EXPECT_EQ(added.item->title, "Support background trays");
  EXPECT_EQ(added.item->details, "Allow agents to spawn worktrees without stealing focus.");
  EXPECT_EQ(added.item->tags, (std::vector<std::string>{"agents", "trays"}));
  EXPECT_EQ(added.item->created_by, "codex");
  EXPECT_EQ(added.item->status, LedgerItemStatus::OPEN);
  EXPECT_EQ(suggest_ledger_branch_name(*added.item), "feat/support-background-trays");

  std::string const prompt = build_ledger_dispatch_prompt(*added.item);
  EXPECT_NE(prompt.find("ldg-1"), std::string::npos);
  EXPECT_NE(prompt.find("Support background trays"), std::string::npos);
  EXPECT_NE(prompt.find("moe ledger done ldg-1"), std::string::npos);

  LedgerMutationResult const dispatched = manager.record_dispatch(
      LedgerDispatchRecord{
          .id = added.item->id,
          .mode = LedgerDispatchMode::SINGLE_AGENT,
          .provider = "antigravity",
          .tray_key = "worktree:/repo/bg-trays",
          .session_id = "agent-4",
          .discussion_id = std::nullopt,
      },
      2000);
  ASSERT_TRUE(dispatched.ok);
  if (!dispatched.item.has_value()) {
    FAIL() << "expected dispatched ledger item";
    return;
  }
  EXPECT_EQ(dispatched.item->status, LedgerItemStatus::IN_PROGRESS);
  EXPECT_EQ(dispatched.item->linked_tray_key,
            std::optional<std::string>("worktree:/repo/bg-trays"));
  EXPECT_EQ(dispatched.item->linked_session_id, std::optional<std::string>("agent-4"));

  LedgerMutationResult const done =
      manager.set_status(added.item->id, LedgerItemStatus::DONE, 3000);
  ASSERT_TRUE(done.ok);
  if (!done.item.has_value()) {
    FAIL() << "expected done ledger item";
    return;
  }
  EXPECT_EQ(done.item->status, LedgerItemStatus::DONE);
  EXPECT_EQ(manager.counts(), (LedgerCounts{.open = 0U, .in_progress = 0U, .done = 1U}));
}

TEST(LedgerManagerTest, ExternalWritesMergeWithoutLostUpdates) {
  std::filesystem::path const dir = unique_test_dir("concurrent");
  LedgerManager parent_mgr = LedgerManager::load_or_recover(dir);
  LedgerManager cli_mgr = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const first = parent_mgr.add(
      LedgerAddRequest{
          .title = "First idea",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
      },
      100);
  ASSERT_TRUE(first.ok);

  // cli_mgr did not explicitly call reload_if_changed before adding; it must still preserve first.
  LedgerMutationResult const second = cli_mgr.add(
      LedgerAddRequest{
          .title = "Second idea from agy",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "agy",
      },
      200);
  ASSERT_TRUE(second.ok);
  if (!second.item.has_value()) {
    FAIL() << "expected second ledger item";
    return;
  }
  EXPECT_EQ(second.item->id, LedgerItemId("ldg-2"));

  EXPECT_TRUE(parent_mgr.reload_if_changed());
  EXPECT_EQ(parent_mgr.items().size(), 2U);
  EXPECT_NE(parent_mgr.find(LedgerItemId("ldg-1")), nullptr);
  EXPECT_NE(parent_mgr.find(LedgerItemId("ldg-2")), nullptr);
}

TEST(LedgerManagerTest, RecoverFromCorruptStoreFile) {
  std::filesystem::path const dir = unique_test_dir("recover");
  std::filesystem::create_directories(dir);
  std::ofstream out(dir / "ledger.pb", std::ios::binary);
  out << "corrupt";
  out.close();

  LedgerManager manager = LedgerManager::load_or_recover(dir);
  EXPECT_TRUE(manager.items().empty());
  EXPECT_TRUE(manager.notice().has_value());
  EXPECT_TRUE(std::filesystem::exists(dir / "ledger.pb.corrupt"));
}

TEST(LedgerManagerTest, RejectsEmptyTitleAndHandlesSuggestedBranch) {
  std::filesystem::path const dir = unique_test_dir("validation");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const empty = manager.add(
      LedgerAddRequest{
          .title = "   \n\t  ",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = {},
      },
      100);
  EXPECT_FALSE(empty.ok);
  EXPECT_TRUE(empty.error.has_value());

  LedgerMutationResult const with_branch = manager.add(
      LedgerAddRequest{
          .title = "Custom branch test",
          .details = {},
          .repository_root = {},
          .suggested_branch = "fix/my-custom-branch",
          .tags = {},
          .created_by = {},
      },
      200);
  ASSERT_TRUE(with_branch.ok);
  if (!with_branch.item.has_value()) {
    FAIL() << "expected ledger item with branch";
    return;
  }
  EXPECT_EQ(suggest_ledger_branch_name(*with_branch.item), "fix/my-custom-branch");

  std::optional<std::string> const json =
      serialize_ledger_snapshot_json(manager.revision(), manager.counts(), manager.items());
  if (!json.has_value()) {
    FAIL() << "expected ledger snapshot JSON";
    return;
  }
  EXPECT_NE(json->find("ledgerSnapshot"), std::string::npos);
  EXPECT_NE(json->find("fix/my-custom-branch"), std::string::npos);
}

TEST(LedgerManagerTest, SupportsLongTitlesUpTo2400BytesWithUtf8SafeTruncation) {
  std::filesystem::path const dir = unique_test_dir("long_title");
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  std::string const within_limit(2000U, 'x');
  LedgerMutationResult const kept = manager.add(
      LedgerAddRequest{
          .title = within_limit,
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
      },
      100);
  ASSERT_TRUE(kept.ok);
  if (!kept.item.has_value()) {
    FAIL() << "expected ledger item with 2000-byte title";
    return;
  }
  EXPECT_EQ(kept.item->title.size(), 2000U);
  EXPECT_EQ(kept.item->title, within_limit);

  std::string straddling(2399U, 'a');
  straddling.append("\xC3\xA9");  // 2-byte UTF-8 sequence straddling byte 2400.
  straddling.append("tail");
  LedgerMutationResult const truncated = manager.add(
      LedgerAddRequest{
          .title = straddling,
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
      },
      200);
  ASSERT_TRUE(truncated.ok);
  if (!truncated.item.has_value()) {
    FAIL() << "expected truncated ledger item";
    return;
  }
  EXPECT_EQ(truncated.item->title.size(), 2399U);
  EXPECT_EQ(truncated.item->title.find('\xC3'), std::string::npos);
}

}  // namespace
}  // namespace moe::parent
