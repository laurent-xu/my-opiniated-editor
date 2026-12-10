#include "src/parent/clipboard/clipboard_store.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "src/base/sha256.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

TEST(ClipboardStoreTest, RoundTripsIndexAndBlobsAndGcsOrphans) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_store_roundtrip";
  std::filesystem::remove_all(root);
  ClipboardStore store(root / "clipboard");

  std::string const short_text = "hello world";
  std::string const long_text(6000U, 'x');
  std::string const orphan_text(6000U, 'z');
  std::string const long_hash = base::sha256_hex(long_text);
  std::string const orphan_hash = base::sha256_hex(orphan_text);

  store.write_blob({.sha256_hex = long_hash, .content = long_text});
  store.write_blob({.sha256_hex = orphan_hash, .content = orphan_text});

  ClipboardIndexSnapshot snapshot;
  snapshot.next_sequence = 5U;
  snapshot.next_entry_id = 3U;
  snapshot.short_entries.push_back(ClipboardEntryMetadata{
      .id = ClipboardEntryId("clip-1"),
      .sequence = 3U,
      .tier = ClipboardTier::SHORT,
      .source = ClipboardSource::PANE_SELECTION,
      .updated_at_ms = 1000,
      .byte_size = short_text.size(),
      .sha256_hex = base::sha256_hex(short_text),
      .preview_line = short_text,
      .inline_text = short_text,
  });
  snapshot.long_entries.push_back(ClipboardEntryMetadata{
      .id = ClipboardEntryId("clip-2"),
      .sequence = 4U,
      .tier = ClipboardTier::LONG,
      .source = ClipboardSource::EDITOR,
      .updated_at_ms = 2000,
      .byte_size = long_text.size(),
      .sha256_hex = long_hash,
      .preview_line = "xxx...",
      .inline_text = std::nullopt,
  });

  store.save(snapshot);
  store.gc_blobs({long_hash});

  ClipboardIndexSnapshot const loaded = store.load();
  EXPECT_EQ(loaded.next_sequence, 5U);
  EXPECT_EQ(loaded.next_entry_id, 3U);
  ASSERT_EQ(loaded.short_entries.size(), 1U);
  EXPECT_EQ(loaded.short_entries[0].inline_text, short_text);
  ASSERT_EQ(loaded.long_entries.size(), 1U);
  EXPECT_EQ(loaded.long_entries[0].sha256_hex, long_hash);

  EXPECT_TRUE(store.has_blob(long_hash));
  EXPECT_FALSE(store.has_blob(orphan_hash));
  EXPECT_FALSE(store.has_blob("not-a-valid-sha256"));
  EXPECT_EQ(store.read_blob(long_hash), long_text);
  EXPECT_FALSE(store.read_blob(orphan_hash).has_value());
}

TEST(ClipboardStoreTest, MissingIndexReturnsEmptySnapshot) {
  std::filesystem::path const root =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_store_empty";
  std::filesystem::remove_all(root);
  ClipboardStore const store(root / "clipboard");
  ClipboardIndexSnapshot const loaded = store.load();
  EXPECT_TRUE(loaded.short_entries.empty());
  EXPECT_TRUE(loaded.long_entries.empty());
}

}  // namespace
}  // namespace moe::parent
