#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "src/base/terminal_size.h"
#include "src/parent/overlay/overlay.h"

namespace moe::parent {

class ContentPtySession;
class TerminalScreen;

class TextEditorOverlay : public Overlay {
 public:
  [[nodiscard]] static std::unique_ptr<TextEditorOverlay> start(
      std::string editor_executable, std::string_view initial_text,
      std::filesystem::path const& working_directory, base::TerminalSize size);

  TextEditorOverlay(TextEditorOverlay const&) = delete;
  TextEditorOverlay& operator=(TextEditorOverlay const&) = delete;
  ~TextEditorOverlay() override;

  void write_input(std::string_view bytes) override;
  [[nodiscard]] bool read_process_output() override;
  [[nodiscard]] std::optional<std::string> take_pending_output();
  [[nodiscard]] bool refresh_process_state() override;
  void resize(base::TerminalSize size) override;
  [[nodiscard]] std::optional<base::FileDescriptor> process_file_descriptor() const override;
  [[nodiscard]] std::string redraw_output() const override;
  [[nodiscard]] bool bracketed_paste_enabled() const noexcept;

  [[nodiscard]] bool finished() const noexcept;
  [[nodiscard]] std::optional<int> exit_code() const noexcept;
  [[nodiscard]] std::string const& executable() const noexcept;
  [[nodiscard]] std::optional<std::string> const& edited_text() const noexcept;
  [[nodiscard]] std::filesystem::path const& temp_file_path() const noexcept;

 private:
  TextEditorOverlay(std::unique_ptr<ContentPtySession> session, std::string editor_executable,
                    std::filesystem::path temp_file_path, base::TerminalSize size);

  void read_edited_file();

  std::unique_ptr<ContentPtySession> session;
  std::string editor_command;
  std::filesystem::path temp_path;
  base::TerminalSize terminal_size;
  std::unique_ptr<TerminalScreen> terminal_screen;
  std::string pending_output;
  bool process_finished = false;
  std::optional<int> process_exit_code;
  std::optional<std::string> result_text;
};

}  // namespace moe::parent
