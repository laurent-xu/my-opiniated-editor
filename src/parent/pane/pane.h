#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/process_id.h"
#include "src/base/terminal_size.h"
#include "src/parent/pane/pane_config.h"
#include "src/parent/shell/shell_prompt_tracker.h"
#include "src/parent/terminal/screen/terminal_position.h"
#include "src/process/process_exit_status.h"

namespace moe::parent {

class ContentPtySession;
class TerminalScreen;

class Pane {
 public:
  static std::unique_ptr<Pane> start(PaneConfig const& config);

  Pane(Pane const&) = delete;
  Pane& operator=(Pane const&) = delete;
  ~Pane();

  void write_input(std::string_view bytes);
  [[nodiscard]] std::optional<std::size_t> write_input_nonblocking_chunk(std::string_view bytes);
  [[nodiscard]] std::optional<std::string> read_output();
  [[nodiscard]] bool has_foreground_process() const noexcept;
  [[nodiscard]] std::optional<base::ProcessId> foreground_process_group() const noexcept;
  [[nodiscard]] bool is_prompt_ready() const noexcept;
  [[nodiscard]] bool bracketed_paste_enabled() const noexcept;
  [[nodiscard]] std::uint64_t prompt_generation() const noexcept;
  [[nodiscard]] bool launch_command(std::vector<std::string> const& command);
  void interrupt_foreground() const noexcept;
  [[nodiscard]] std::optional<base::ProcessId> terminate_foreground() const noexcept;
  [[nodiscard]] std::string redraw_output() const;
  [[nodiscard]] std::string redraw_output_at(TerminalPosition origin) const;
  [[nodiscard]] std::string preview_output(TerminalPosition origin,
                                           base::TerminalSize region_size) const;
  void resize(base::TerminalSize size);
  [[nodiscard]] base::TerminalSize size() const noexcept;
  [[nodiscard]] std::optional<process::ProcessExitStatus> try_wait_for_exit() noexcept;
  [[nodiscard]] base::FileDescriptor file_descriptor() const;
  [[nodiscard]] base::ProcessId child_pid() const;

 private:
  Pane(std::unique_ptr<ContentPtySession> content, base::TerminalSize size);

  std::unique_ptr<ContentPtySession> content;
  std::unique_ptr<TerminalScreen> terminal_screen;
  ShellPromptTracker prompt_tracker;
  base::TerminalSize current_size;
};

}  // namespace moe::parent
