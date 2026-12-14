#include "src/parent/ledger/ledger_overlay.h"

#include <gtest/gtest.h>
#include <poll.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/parent/ledger/ledger_manager.h"
#include "src/parent/ledger/ledger_types.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

LedgerPriorityScore must_score(int const value) {
  std::optional<LedgerPriorityScore> const parsed = LedgerPriorityScore::from_int(value);
  if (!parsed.has_value()) {
    throw std::invalid_argument("unexpected invalid test priority score");
  }
  return *parsed;
}

std::filesystem::path fake_fzf_path() {
  return test_support::runfile_path("test/fixtures/fake_fzf");
}

void drain_until(LedgerOverlay& overlay, std::chrono::milliseconds const timeout,
                 auto&& predicate) {
  auto const deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline && !predicate()) {
    std::optional<base::FileDescriptor> const fd = overlay.process_file_descriptor();
    if (!fd.has_value()) {
      static_cast<void>(overlay.refresh_process_state());
      break;
    }
    pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
    if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      static_cast<void>(overlay.read_process_output());
    }
    static_cast<void>(overlay.refresh_process_state());
  }
}

TEST(LedgerOverlayTest, FiltersViewsNavigatesSelectsAndRendersPreview) {
  std::filesystem::path const dir =
      test_support::required_environment_path("TEST_TMPDIR") / "ledger_overlay" / "store";
  std::filesystem::remove_all(dir);
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const first = manager.add(
      LedgerAddRequest{
          .title = "First open idea",
          .details = "Detailed notes for first idea",
          .repository_root = "/tmp/example-repo",
          .suggested_branch = "feat/first-idea",
          .tags = {"ui"},
          .created_by = "Agy",
          .priority_scores = {},
      },
      1000);
  LedgerMutationResult const second = manager.add(
      LedgerAddRequest{
          .title = "Second open idea",
          .details = "Details for second",
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "Codex",
          .priority_scores = {},
      },
      2000);
  LedgerMutationResult const done = manager.add(
      LedgerAddRequest{
          .title = "Completed idea",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {},
      },
      3000);
  if (!first.ok || !first.item.has_value() || !second.ok || !second.item.has_value() || !done.ok ||
      !done.item.has_value()) {
    FAIL() << "expected seeded ledger items";
    return;
  }
  LedgerItemId const first_id = first.item->id;
  LedgerItemId const second_id = second.item->id;
  ASSERT_TRUE(manager.set_status(done.item->id, LedgerItemStatus::DONE, 3500).ok);

  std::vector<LedgerPickerRow> const active_rows =
      build_ledger_picker_rows(manager, LedgerPickerView::ACTIVE);
  ASSERT_EQ(active_rows.size(), 2U);
  EXPECT_EQ(active_rows[0].id, second_id);
  EXPECT_EQ(active_rows[1].id, first_id);

  std::vector<LedgerPickerRow> const all_rows =
      build_ledger_picker_rows(manager, LedgerPickerView::ALL);
  ASSERT_EQ(all_rows.size(), 3U);

  std::unique_ptr<LedgerOverlay> overlay = LedgerOverlay::start(
      fake_fzf_path().string(), LedgerPickerView::ACTIVE, active_rows, {.rows = 24, .cols = 80});

  bool ready = false;
  auto const ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!ready && std::chrono::steady_clock::now() < ready_deadline) {
    if (std::optional<base::FileDescriptor> const fd = overlay->process_file_descriptor();
        fd.has_value()) {
      pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN) != 0) {
        ready = overlay->read_process_output();
      }
    }
  }
  ASSERT_TRUE(ready);

  // Move down to first_id and press Enter.
  overlay->write_input("\x1b[B");
  drain_until(*overlay, std::chrono::seconds(5),
              [&]() { return overlay->highlighted_item_id() == first_id; });
  EXPECT_EQ(overlay->highlighted_item_id(), first_id);

  overlay->write_input("\r");
  drain_until(*overlay, std::chrono::seconds(5), [&]() { return overlay->finished(); });
  EXPECT_TRUE(overlay->finished());
  EXPECT_EQ(overlay->selected_item_id(), first_id);

  testing::internal::CaptureStdout();
  EXPECT_EQ(run_ledger_preview_command(dir, first_id.value()), 0);
  std::string const preview = testing::internal::GetCapturedStdout();
  EXPECT_NE(preview.find("First open idea"), std::string::npos);
  EXPECT_NE(preview.find("Detailed notes for first idea"), std::string::npos);
  EXPECT_NE(preview.find("feat/first-idea"), std::string::npos);
  EXPECT_NE(preview.find("#ui"), std::string::npos);
}

TEST(LedgerOverlayTest, OrdersByPriorityScoreAndRendersScoresInRowsAndPreview) {
  std::filesystem::path const dir =
      test_support::required_environment_path("TEST_TMPDIR") / "ledger_overlay_priority" / "store";
  std::filesystem::remove_all(dir);
  LedgerManager manager = LedgerManager::load_or_recover(dir);

  LedgerMutationResult const low = manager.add(
      LedgerAddRequest{
          .title = "Lower priority idea",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {LedgerPriorityScoreEntry{.scorer = "human", .score = must_score(40)}},
      },
      2000);
  LedgerMutationResult const high = manager.add(
      LedgerAddRequest{
          .title = "Higher priority idea",
          .details = "Should sort first despite older timestamp",
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores =
              {
                  LedgerPriorityScoreEntry{.scorer = "human", .score = must_score(80)},
                  LedgerPriorityScoreEntry{.scorer = "gpt-5.4", .score = must_score(75)},
              },
      },
      1000);
  LedgerMutationResult const unscored = manager.add(
      LedgerAddRequest{
          .title = "Unscored newest idea",
          .details = {},
          .repository_root = {},
          .suggested_branch = {},
          .tags = {},
          .created_by = "user",
          .priority_scores = {},
      },
      3000);
  ASSERT_TRUE(low.ok && high.ok && unscored.ok);
  if (!low.item.has_value() || !high.item.has_value() || !unscored.item.has_value()) {
    FAIL() << "expected seeded items";
    return;
  }

  std::vector<LedgerPickerRow> const rows =
      build_ledger_picker_rows(manager, LedgerPickerView::ACTIVE);
  ASSERT_EQ(rows.size(), 3U);
  EXPECT_EQ(rows[0].id, high.item->id);
  EXPECT_EQ(rows[1].id, low.item->id);
  EXPECT_EQ(rows[2].id, unscored.item->id);
  EXPECT_NE(rows[0].display_line.find("[P:77.5]"), std::string::npos);
  EXPECT_NE(rows[1].display_line.find("[P:40]"), std::string::npos);
  EXPECT_EQ(rows[2].display_line.find("[P:"), std::string::npos);

  testing::internal::CaptureStdout();
  EXPECT_EQ(run_ledger_preview_command(dir, high.item->id.value()), 0);
  std::string const preview = testing::internal::GetCapturedStdout();
  EXPECT_NE(preview.find("Priority: 77.5 (human: 80, gpt-5.4: 75)"), std::string::npos);
}

}  // namespace
}  // namespace moe::parent
