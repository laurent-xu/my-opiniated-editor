#include "src/parent/clipboard/clipboard_overlay.h"

#include <gtest/gtest.h>
#include <poll.h>

#include <chrono>
#include <filesystem>
#include <string>

#include "src/parent/clipboard/clipboard_manager.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

std::filesystem::path fake_fzf_path() {
  return test_support::runfile_path("test/fixtures/fake_fzf");
}

void drain_until(ClipboardOverlay& overlay, std::chrono::milliseconds const timeout,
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

TEST(ClipboardOverlayTest, NavigatesAndSelectsStableEntryId) {
  std::filesystem::path const dir =
      test_support::required_environment_path("TEST_TMPDIR") / "clipboard_overlay" / "clip";
  std::filesystem::remove_all(dir);
  ClipboardManager manager = ClipboardManager::load_or_recover(dir);
  ClipboardPushResult const first =
      manager.push("first snippet", ClipboardSource::PANE_SELECTION, 1000);
  ClipboardPushResult const second = manager.push("second snippet", ClipboardSource::EDITOR, 2000);
  if (!first.entry.has_value() || !second.entry.has_value()) {
    FAIL() << "expected clipboard push entries";
    return;
  }
  ClipboardEntryId const first_id = first.entry->metadata.id;

  std::vector<ClipboardPickerRow> const rows =
      build_clipboard_picker_rows(manager, ClipboardView::ALL, 3000);
  ASSERT_EQ(rows.size(), 2U);
  EXPECT_EQ(rows[0].display_line.find("[S]"), std::string::npos);
  EXPECT_EQ(rows[0].display_line.find("[L]"), std::string::npos);

  std::unique_ptr<ClipboardOverlay> overlay = ClipboardOverlay::start(
      fake_fzf_path().string(), ClipboardView::ALL, rows, {.rows = 24, .cols = 80});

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

  // Move down to second row (which is "first snippet") and press Enter.
  overlay->write_input("\x1b[B");
  drain_until(*overlay, std::chrono::seconds(5),
              [&]() { return overlay->highlighted_entry_id() == first_id; });
  EXPECT_EQ(overlay->highlighted_entry_id(), first_id);

  overlay->write_input("\r");
  drain_until(*overlay, std::chrono::seconds(5), [&]() { return overlay->finished(); });
  EXPECT_TRUE(overlay->finished());
  EXPECT_EQ(overlay->selected_entry_id(), first_id);

  // Verify stable-ID preview reads the requested entry even after newer entries are pushed.
  static_cast<void>(manager.push("third snippet", ClipboardSource::EDITOR, 3000));
  testing::internal::CaptureStdout();
  EXPECT_EQ(run_clipboard_preview_command(dir, first_id.value()), 0);
  EXPECT_EQ(testing::internal::GetCapturedStdout(), "first snippet");
}

}  // namespace
}  // namespace moe::parent
