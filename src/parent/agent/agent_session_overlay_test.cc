#include "src/parent/agent/agent_session_overlay.h"

#include <gtest/gtest.h>
#include <poll.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

TEST(AgentSessionOverlayTest, SelectsExactSessionIdAndReloadsArchiveView) {
  std::filesystem::path const fake_fzf = test_support::runfile_path("test/fixtures/fake_fzf");
  std::vector<AgentSessionPickerRow> const recent_rows{
      {.id = AgentSessionId("agent-1"), .display_line = "P1  Action  Codex   tray 1  pane 1  2m"},
      {.id = AgentSessionId("agent-2"), .display_line = "    Unread  Agy     tray 2  pane 2  5m"},
  };

  std::unique_ptr<AgentSessionOverlay> overlay =
      AgentSessionOverlay::start(fake_fzf.string(), AgentPickerView::RECENT, recent_rows,
                                 base::TerminalSize{.rows = 24, .cols = 80});
  EXPECT_EQ(overlay->view(), AgentPickerView::RECENT);
  EXPECT_GT(overlay->available_region_above().rows, 0);
  EXPECT_EQ(overlay->available_region_above().cols, 80);
  EXPECT_EQ(overlay->highlighted_session_id(), AgentSessionId("agent-1"));

  // Reload to Archive view and select the first row.
  std::vector<AgentSessionPickerRow> const archive_rows{
      {.id = AgentSessionId("agent-9"), .display_line = "    Archived  Claude  tray 3  pane 9  3d"},
  };
  overlay->reload(AgentPickerView::ARCHIVE, archive_rows);
  EXPECT_EQ(overlay->view(), AgentPickerView::ARCHIVE);

  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  bool ready = false;
  while (!ready && std::chrono::steady_clock::now() < deadline) {
    if (std::optional<base::FileDescriptor> const fd = overlay->process_file_descriptor();
        fd.has_value()) {
      pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN) != 0) {
        ready = overlay->read_process_output();
      }
    }
  }
  ASSERT_TRUE(ready);

  overlay->write_input("\r");
  while (!overlay->finished() && std::chrono::steady_clock::now() < deadline) {
    if (std::optional<base::FileDescriptor> const fd = overlay->process_file_descriptor();
        fd.has_value()) {
      pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN) != 0) {
        static_cast<void>(overlay->read_process_output());
      }
    }
    static_cast<void>(overlay->refresh_process_state());
  }
  ASSERT_TRUE(overlay->finished());
  EXPECT_EQ(overlay->selected_session_id(), AgentSessionId("agent-9"));
  EXPECT_FALSE(overlay->selected_discussion_id().has_value());

  // Verify discussion rows preserve discussion_id without a fake AgentSessionId.
  std::vector<AgentSessionPickerRow> const disc_rows{
      {.id = std::nullopt,
       .display_line = "    Unread    Discuss tray 1  Verified  1m  Topic",
       .discussion_id = "disc-1"},
  };
  overlay->reload(AgentPickerView::RECENT, disc_rows, std::nullopt, std::string("disc-1"));
  EXPECT_FALSE(overlay->highlighted_session_id().has_value());
  EXPECT_EQ(overlay->highlighted_discussion_id(), "disc-1");
}

}  // namespace
}  // namespace moe::parent
