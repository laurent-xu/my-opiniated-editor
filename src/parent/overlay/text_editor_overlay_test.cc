#include "src/parent/overlay/text_editor_overlay.h"

#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>

#include "gtest/gtest.h"

namespace {

std::filesystem::path write_fake_editor_script(std::filesystem::path const& script,
                                               std::string_view const body) {
  std::ofstream out(script);
  out << "#!/bin/sh\n" << body << "\n";
  out.close();
  ::chmod(script.c_str(), 0700);
  return script;
}

void wait_until_finished(moe::parent::TextEditorOverlay& overlay) {
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!overlay.finished() && std::chrono::steady_clock::now() < deadline) {
    if (std::optional<moe::base::FileDescriptor> const fd = overlay.process_file_descriptor();
        fd.has_value()) {
      pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 50) > 0) {
        static_cast<void>(overlay.read_process_output());
      }
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    static_cast<void>(overlay.refresh_process_state());
  }
}

TEST(TextEditorOverlayTest, WritesInitialTextReadsEditedMultilineResultAndCleansTempFile) {
  std::filesystem::path const work_dir = std::filesystem::temp_directory_path() /
                                         ("moe-text-editor-test-" + std::to_string(::getpid()));
  std::error_code ec;
  std::filesystem::create_directories(work_dir, ec);

  std::filesystem::path const fake_editor =
      write_fake_editor_script(work_dir / "fake_editor.sh",
                               "printf 'first line\\nsecond line\\n' > \"$1\"\n"
                               "printf 'EDITOR_READY\\n'\n"
                               "exit 0");

  std::filesystem::path temp_path;
  {
    std::unique_ptr<moe::parent::TextEditorOverlay> overlay =
        moe::parent::TextEditorOverlay::start(fake_editor.string(), "initial\nquery", work_dir,
                                              moe::base::TerminalSize{.rows = 24, .cols = 80});
    temp_path = overlay->temp_file_path();
    EXPECT_TRUE(std::filesystem::exists(temp_path));
    wait_until_finished(*overlay);
    ASSERT_TRUE(overlay->finished());
    EXPECT_EQ(overlay->edited_text(), std::optional<std::string>("first line\nsecond line"));
  }
  EXPECT_FALSE(std::filesystem::exists(temp_path));
  std::filesystem::remove_all(work_dir, ec);
}

TEST(TextEditorOverlayTest, NonZeroExitCancelsWithoutApplyingEdits) {
  std::filesystem::path const work_dir = std::filesystem::temp_directory_path() /
                                         ("moe-text-editor-cancel-" + std::to_string(::getpid()));
  std::error_code ec;
  std::filesystem::create_directories(work_dir, ec);

  std::filesystem::path const fake_editor =
      write_fake_editor_script(work_dir / "cancel_editor.sh",
                               "printf 'should not apply\\n' > \"$1\"\n"
                               "exit 1");

  std::unique_ptr<moe::parent::TextEditorOverlay> overlay = moe::parent::TextEditorOverlay::start(
      fake_editor.string(), "keep me", work_dir, moe::base::TerminalSize{.rows = 24, .cols = 80});
  wait_until_finished(*overlay);
  ASSERT_TRUE(overlay->finished());
  EXPECT_EQ(overlay->exit_code(), std::optional<int>(1));
  EXPECT_FALSE(overlay->edited_text().has_value());
  overlay.reset();
  std::filesystem::remove_all(work_dir, ec);
}

TEST(TextEditorOverlayTest, RealNeovimEditsAndSavesBuffer) {
  std::filesystem::path const nvim("/run/current-system/sw/bin/nvim");
  if (::access(nvim.c_str(), X_OK) != 0) {
    GTEST_SKIP() << "neovim not installed at " << nvim;
  }
  static_cast<void>(::setenv("TERM", "xterm-256color", 1));
  std::filesystem::path const work_dir = std::filesystem::temp_directory_path() /
                                         ("moe-text-editor-nvim-" + std::to_string(::getpid()));
  std::error_code ec;
  std::filesystem::create_directories(work_dir, ec);
  static_cast<void>(::setenv("XDG_STATE_HOME", work_dir.c_str(), 1));
  static_cast<void>(::setenv("XDG_DATA_HOME", work_dir.c_str(), 1));
  static_cast<void>(::setenv("XDG_CACHE_HOME", work_dir.c_str(), 1));

  std::unique_ptr<moe::parent::TextEditorOverlay> overlay = moe::parent::TextEditorOverlay::start(
      nvim.string(), "hello", work_dir, moe::base::TerminalSize{.rows = 24, .cols = 80});
  auto const startup_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  bool saw_buffer_text = false;
  bool replied_terminal_query = false;
  std::string raw_output;
  while (!saw_buffer_text && !overlay->finished() &&
         std::chrono::steady_clock::now() < startup_deadline) {
    if (std::optional<moe::base::FileDescriptor> const fd = overlay->process_file_descriptor();
        fd.has_value()) {
      pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 50) > 0 && overlay->read_process_output()) {
        if (std::optional<std::string> chunk = overlay->take_pending_output(); chunk.has_value()) {
          raw_output.append(*chunk);
          if (!replied_terminal_query && chunk->find("\x1b]11;?") != std::string::npos) {
            overlay->write_input("\x1b]11;rgb:0b0b/0d0d/0e0e\x07\x1b[?62;c");
            replied_terminal_query = true;
          }
        }
        if (raw_output.find("hello") != std::string::npos ||
            overlay->redraw_output().find("hello") != std::string::npos) {
          saw_buffer_text = true;
        }
      }
    }
    static_cast<void>(overlay->refresh_process_state());
  }
  ASSERT_TRUE(saw_buffer_text) << "raw_output=" << raw_output
                               << " finished=" << overlay->finished();
  ASSERT_FALSE(overlay->finished());

  overlay->write_input("A world");
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  overlay->write_input("\x1b");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  overlay->write_input(":wq\r");
  wait_until_finished(*overlay);
  ASSERT_TRUE(overlay->finished());
  EXPECT_EQ(overlay->exit_code(), std::optional<int>(0));
  EXPECT_EQ(overlay->edited_text(), std::optional<std::string>("hello world"));

  overlay.reset();
  std::filesystem::remove_all(work_dir, ec);
}

}  // namespace
