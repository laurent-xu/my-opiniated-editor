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
  EXPECT_FALSE(overlay->edited_text().has_value());
  overlay.reset();
  std::filesystem::remove_all(work_dir, ec);
}

}  // namespace
