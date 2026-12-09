#include "src/parent/clipboard/clipboard_manager.h"

#include <gtest/gtest.h>

#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

ClipboardEntry require_entry(std::optional<ClipboardEntry> entry) {
  if (!entry.has_value()) {
    throw std::runtime_error("expected clipboard entry");
  }
  return std::move(*entry);
}

TEST(ClipboardManagerTest, SeparatesShortAndLongQueuesAndEnforcesLimits) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_limits";
  std::filesystem::remove_all(root);
  ClipboardConfig config{
      .short_max_bytes = 32U,
      .short_max_entries = 3U,
      .long_max_total_bytes = 120U,
      .max_single_entry_bytes = 200U,
  };
  ClipboardManager manager = ClipboardManager::load_or_recover(root / "clip", config);

  EXPECT_TRUE(manager.push("a", ClipboardSource::PANE_SELECTION, 100).accepted);
  EXPECT_TRUE(manager.push("b", ClipboardSource::PANE_SELECTION, 200).accepted);
  EXPECT_TRUE(manager.push("c", ClipboardSource::PANE_SELECTION, 300).accepted);
  EXPECT_TRUE(manager.push("d", ClipboardSource::PANE_SELECTION, 400).accepted);

  std::vector<ClipboardEntryMetadata> const shorts = manager.list(ClipboardView::SHORT);
  ASSERT_EQ(shorts.size(), 3U);
  EXPECT_EQ(shorts[0].inline_text, "d");
  EXPECT_EQ(shorts[1].inline_text, "c");
  EXPECT_EQ(shorts[2].inline_text, "b");

  std::string const long1(50U, '1');
  std::string const long2(50U, '2');
  std::string const long3(50U, '3');
  EXPECT_TRUE(manager.push(long1, ClipboardSource::EDITOR, 500).accepted);
  EXPECT_TRUE(manager.push(long2, ClipboardSource::EDITOR, 600).accepted);
  EXPECT_TRUE(manager.push(long3, ClipboardSource::EDITOR, 700).accepted);

  std::vector<ClipboardEntryMetadata> const longs = manager.list(ClipboardView::LONG);
  ASSERT_EQ(longs.size(), 2U);
  EXPECT_EQ(require_entry(manager.entry(longs[0].id)).text, long3);
  EXPECT_EQ(require_entry(manager.entry(longs[1].id)).text, long2);
  EXPECT_EQ(manager.stats().long_total_bytes, 100U);

  // Latest across both tiers is long3.
  EXPECT_EQ(require_entry(manager.latest()).text, long3);

  // Rejects entries over max_single_entry_bytes.
  ClipboardPushResult const rejected =
      manager.push(std::string(201U, 'x'), ClipboardSource::CLIENT_EXTENSION, 800);
  EXPECT_FALSE(rejected.accepted);
  EXPECT_TRUE(rejected.error.has_value());
}

TEST(ClipboardManagerTest, LruDeduplicationAndPromoteAcrossTiersAndPersistence) {
  std::filesystem::path const dir =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_persist" / "clip";
  std::filesystem::remove_all(dir);
  ClipboardConfig config{
      .short_max_bytes = 32U,
      .short_max_entries = 10U,
      .long_max_total_bytes = 1024U,
      .max_single_entry_bytes = 1024U,
  };

  ClipboardEntryId first_id("");
  {
    ClipboardManager manager = ClipboardManager::load_or_recover(dir, config);
    ClipboardPushResult const first = manager.push("alpha", ClipboardSource::PANE_SELECTION, 100);
    first_id = require_entry(first.entry).metadata.id;
    EXPECT_TRUE(manager.push("beta", ClipboardSource::PANE_SELECTION, 200).accepted);
    EXPECT_TRUE(manager.push(std::string(64U, 'L'), ClipboardSource::EDITOR, 300).accepted);

    // Deduplicating "beta" moves it to top without creating a second entry.
    ClipboardPushResult const dup = manager.push("beta", ClipboardSource::CLIENT_EXTENSION, 400);
    EXPECT_TRUE(dup.changed);
    EXPECT_EQ(manager.stats().short_count, 2U);
    EXPECT_EQ(require_entry(manager.latest()).text, "beta");

    // Repeating the current top is a no-op (changed == false).
    ClipboardPushResult const same = manager.push("beta", ClipboardSource::CLIENT_EXTENSION, 450);
    EXPECT_TRUE(same.accepted);
    EXPECT_FALSE(same.changed);

    // Promote "alpha" to top globally.
    ClipboardEntry const promoted = require_entry(manager.promote(first_id, 500));
    EXPECT_EQ(promoted.text, "alpha");
    EXPECT_EQ(require_entry(manager.latest()).text, "alpha");
  }

  // Reload from disk and confirm order & content survived.
  ClipboardManager reloaded = ClipboardManager::load_or_recover(dir, config);
  EXPECT_EQ(require_entry(reloaded.latest()).text, "alpha");
  std::vector<ClipboardEntryMetadata> const all = reloaded.list(ClipboardView::ALL);
  ASSERT_EQ(all.size(), 3U);
  EXPECT_EQ(require_entry(reloaded.entry(all[0].id)).text, "alpha");
  EXPECT_EQ(require_entry(reloaded.entry(all[1].id)).text, "beta");
  EXPECT_EQ(require_entry(reloaded.entry(all[2].id)).text, std::string(64U, 'L'));
}

TEST(ClipboardManagerTest, RecoversFromCorruptIndexFile) {
  std::filesystem::path const dir =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_corrupt" / "clip";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  {
    std::ofstream bad(dir / "index.pb", std::ios::binary);
    bad << "not a valid protobuf";
  }
  ClipboardManager const manager = ClipboardManager::load_or_recover(dir);
  EXPECT_TRUE(manager.list(ClipboardView::ALL).empty());
  EXPECT_TRUE(manager.notice().has_value());
  EXPECT_TRUE(std::filesystem::exists(dir / "index.pb.corrupt"));
}

TEST(ClipboardManagerTest, TwoManagersSharingDirectoryStayInSyncWithoutClobbering) {
  std::filesystem::path const dir =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_multi_instance" / "clip";
  std::filesystem::remove_all(dir);

  ClipboardManager instance_a = ClipboardManager::load_or_recover(dir);
  ClipboardManager instance_b = ClipboardManager::load_or_recover(dir);

  ASSERT_TRUE(instance_a.push("from-a", ClipboardSource::PANE_SELECTION, 100).accepted);
  EXPECT_TRUE(instance_b.reload_if_changed());
  EXPECT_EQ(require_entry(instance_b.latest()).text, "from-a");

  // Pushing from instance_b reloads instance_a's state under flock rather than overwriting it.
  ASSERT_TRUE(instance_b.push("from-b", ClipboardSource::EDITOR, 200).accepted);
  EXPECT_TRUE(instance_a.reload_if_changed());
  std::vector<ClipboardEntryMetadata> const all = instance_a.list(ClipboardView::ALL);
  ASSERT_EQ(all.size(), 2U);
  EXPECT_EQ(require_entry(instance_a.entry(all[0].id)).text, "from-b");
  EXPECT_EQ(require_entry(instance_a.entry(all[1].id)).text, "from-a");
}

}  // namespace
}  // namespace moe::parent
