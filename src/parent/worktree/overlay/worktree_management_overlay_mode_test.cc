#include <filesystem>
#include <memory>
#include <string>

#include "gtest/gtest.h"
#include "src/base/terminal_size.h"
#include "src/parent/overlay/overlay_footer.h"
#include "src/parent/test/support/test_paths.h"
#include "src/parent/tray/tray_id.h"
#include "src/parent/tray/tray_number.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/overlay/worktree_management_overlay_test_support.h"

namespace {

using moe::parent::test_support::required_environment_path;
using moe::parent::test_support::save_empty_worktree_registry;
using moe::parent::test_support::worktree_overlay_mode_labels;

TEST(WorktreeManagementOverlayTest, CyclesThreeModesAndPreservesRepositoryInput) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "overlay";
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::base::TerminalSize const size{.rows = 24, .cols = 100};
  save_empty_worktree_registry(registry_path);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root, "/unused/git", "/unused/fzf",
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), {}, size);
  EXPECT_TRUE(overlay->redraw_output().starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 0, size)));

  overlay->write_input("\t");
  EXPECT_TRUE(overlay->redraw_output().starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 1, size)));
  EXPECT_NE(overlay->redraw_output().find("No registered repositories"), std::string::npos);
  EXPECT_EQ(overlay->opaque_region_start_row(), 16);

  overlay->write_input("\tnew-repository");
  std::string const repository_form = overlay->redraw_output();
  std::size_t const form_input_position = repository_form.find("> new-repository");
  ASSERT_NE(form_input_position, std::string::npos);
  EXPECT_EQ(repository_form.find("[Add repository]"), std::string::npos);
  EXPECT_TRUE(repository_form.starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 2, size)));
  EXPECT_EQ(overlay->opaque_region_start_row(), 16);

  overlay->write_input("\x1b[Z");
  EXPECT_TRUE(overlay->redraw_output().starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 1, size)));

  overlay->write_input("\t");
  std::string const restored_repository_form = overlay->redraw_output();
  EXPECT_NE(restored_repository_form.find("> new-repository"), std::string::npos);
  EXPECT_NE(restored_repository_form.find("Repository root:"), std::string::npos);

  overlay->write_input("\rpartial-clone-url");
  ASSERT_NE(overlay->redraw_output().find("> partial-clone-url"), std::string::npos);
  overlay->write_input("\t");
  EXPECT_TRUE(overlay->redraw_output().starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 3, size)));
  EXPECT_NE(overlay->redraw_output().find("No registered repositories"), std::string::npos);
  overlay->write_input("\t");
  EXPECT_TRUE(overlay->redraw_output().starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 0, size)));
  overlay->write_input("\x1b[Z\x1b[Z");
  std::string const restored_clone_form = overlay->redraw_output();
  EXPECT_NE(restored_clone_form.find("Clone URL:"), std::string::npos);
  EXPECT_NE(restored_clone_form.find("> partial-clone-url"), std::string::npos);

  overlay->write_input("\rmoe");
  std::string const nickname_form = overlay->redraw_output();
  EXPECT_NE(nickname_form.find("Nickname (optional):"), std::string::npos);
  EXPECT_NE(nickname_form.find("> moe"), std::string::npos);
}

TEST(WorktreeManagementOverlayTest, PreservesSs3ArrowSequencesInTextFields) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "overlay-ss3";
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::base::TerminalSize const size{.rows = 24, .cols = 100};
  save_empty_worktree_registry(registry_path);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root, "/unused/git", "/unused/fzf",
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), {}, size);
  overlay->write_input("\t\tac");
  overlay->write_input("\x1bODb");
  std::string const form = overlay->redraw_output();
  EXPECT_NE(form.find("> abc"), std::string::npos);
  EXPECT_EQ(form.find("> acD"), std::string::npos);
}

TEST(WorktreeManagementOverlayTest, SlicesAndAlignsCursorByUtf8DisplayColumns) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "overlay-utf8";
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::base::TerminalSize const size{.rows = 24, .cols = 12};
  save_empty_worktree_registry(registry_path);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root, "/unused/git", "/unused/fzf",
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), {}, size);
  overlay->write_input("\t\tcaf\xC3\xA9");
  std::string const form = overlay->redraw_output();

  // "> " (2 cols) + "cafe" with e-acute (4 cols) = 6 display cols -> 1-based cursor column 7.
  EXPECT_NE(form.find("> caf\xC3\xA9      "), std::string::npos);
  EXPECT_NE(form.find(";7H"), std::string::npos);

  // Add enough UTF-8 characters to force horizontal scrolling past width=12 without splitting
  // multi-byte UTF-8 sequences.
  overlay->write_input("-\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
  std::string const scrolled = overlay->redraw_output();
  for (std::size_t index = 0; index < scrolled.size(); ++index) {
    auto const byte = static_cast<unsigned char>(scrolled[index]);
    if (byte == 0xC3U) {
      ASSERT_LT(index + 1U, scrolled.size());
      EXPECT_EQ(static_cast<unsigned char>(scrolled[index + 1U]), 0xA9U);
    } else if (byte == 0xA9U) {
      ASSERT_GT(index, 0U);
      EXPECT_EQ(static_cast<unsigned char>(scrolled[index - 1U]), 0xC3U);
    }
  }
}

}  // namespace
