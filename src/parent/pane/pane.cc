#include "src/parent/pane/pane.h"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/parent/terminal/content_pty_session.h"
#include "src/parent/terminal/screen/terminal_screen.h"

namespace moe::parent {
namespace {

bool has_unsafe_pty_control_char(std::string_view const argument) noexcept {
  return std::ranges::any_of(argument, [](char const character) noexcept {
    auto const byte = static_cast<unsigned char>(character);
    return byte < 0x20U || byte == 0x7FU;
  });
}

std::string shell_quote_argument(std::string_view const argument) {
  std::string quoted("'");
  for (char const character : argument) {
    if (character == '\0') {
      throw std::invalid_argument("pane launch command contains NUL byte");
    }
    if (character == '\'') {
      quoted.append("'\\''");
    } else {
      quoted.push_back(character);
    }
  }
  quoted.push_back('\'');
  return quoted;
}

}  // namespace

std::unique_ptr<Pane> Pane::start(PaneConfig const& config) {
  std::unique_ptr<ContentPtySession> content =
      ContentPtySession::start(config.command, config.working_directory, config.initial_size);
  return std::unique_ptr<Pane>(new Pane(std::move(content), config.initial_size));
}

Pane::Pane(std::unique_ptr<ContentPtySession> content_pty, base::TerminalSize const size)
    : content(std::move(content_pty)),
      terminal_screen(std::make_unique<TerminalScreen>(size)),
      current_size(size) {
  if (content == nullptr) {
    throw std::invalid_argument("pane requires a content pty");
  }
}

Pane::~Pane() = default;

void Pane::write_input(std::string_view const bytes) {
  if (!bytes.empty()) {
    prompt_tracker.note_input(bytes);
  }
  content->write(bytes);
}

std::optional<std::size_t> Pane::write_input_nonblocking_chunk(std::string_view const bytes) {
  std::optional<std::size_t> const written = content->write_nonblocking_chunk(bytes);
  if (written.has_value() && *written > 0U) {
    prompt_tracker.note_input(bytes.substr(0U, *written));
  }
  return written;
}

std::optional<std::string> Pane::read_output() {
  std::optional<std::string> output = content->read_available();
  if (!output.has_value()) {
    return std::nullopt;
  }
  std::string visible = prompt_tracker.filter_output(*output);
  if (!visible.empty()) {
    terminal_screen->ingest(visible);
  }
  return visible;
}

std::optional<base::ProcessId> Pane::foreground_process_group() const noexcept {
  base::FileDescriptor const fd = content->file_descriptor();
  if (!fd.is_valid()) {
    return std::nullopt;
  }
  pid_t const foreground_pgid = ::tcgetpgrp(fd.value());
  if (foreground_pgid <= 0) {
    return std::nullopt;
  }
  pid_t const shell_pgid = ::getpgid(content->child_pid().value());
  if (shell_pgid <= 0 || foreground_pgid == shell_pgid) {
    return std::nullopt;
  }
  if (::kill(-foreground_pgid, 0) != 0 && errno == ESRCH) {
    return std::nullopt;
  }
  return base::ProcessId(foreground_pgid);
}

bool Pane::has_foreground_process() const noexcept {
  return foreground_process_group().has_value();
}

bool Pane::is_prompt_ready() const noexcept {
  return prompt_tracker.prompt_ready() && !has_foreground_process();
}

bool Pane::bracketed_paste_enabled() const noexcept {
  return terminal_screen->bracketed_paste_enabled();
}

std::uint64_t Pane::prompt_generation() const noexcept {
  return prompt_tracker.prompt_generation();
}

bool Pane::launch_command(std::vector<std::string> const& command) {
  if (command.empty() || !is_prompt_ready()) {
    return false;
  }
  for (std::string const& argument : command) {
    if (has_unsafe_pty_control_char(argument)) {
      return false;
    }
  }
  std::string line(" ");
  for (std::size_t index = 0U; index < command.size(); ++index) {
    if (index > 0U) {
      line.push_back(' ');
    }
    line.append(shell_quote_argument(command[index]));
  }
  line.push_back('\n');
  prompt_tracker.note_input();
  content->write(line);
  return true;
}

void Pane::interrupt_foreground() const noexcept {
  if (std::optional<base::ProcessId> const pgid = foreground_process_group(); pgid.has_value()) {
    static_cast<void>(::kill(-pgid->value(), SIGINT));
  }
}

std::optional<base::ProcessId> Pane::terminate_foreground() const noexcept {
  std::optional<base::ProcessId> const pgid = foreground_process_group();
  if (!pgid.has_value()) {
    return std::nullopt;
  }
  static_cast<void>(::kill(-pgid->value(), SIGTERM));
  return pgid;
}

std::string Pane::redraw_output() const { return terminal_screen->render_snapshot(); }

std::string Pane::redraw_output_at(TerminalPosition const origin) const {
  return terminal_screen->render_region_snapshot(origin);
}

std::string Pane::preview_output(TerminalPosition const origin,
                                 base::TerminalSize const region_size) const {
  return terminal_screen->render_region_snapshot(origin, region_size);
}

void Pane::resize(base::TerminalSize const size) {
  if (size.rows == current_size.rows && size.cols == current_size.cols) {
    return;
  }
  content->resize(size);
  terminal_screen->resize(size);
  current_size = size;
}

base::TerminalSize Pane::size() const noexcept { return current_size; }

std::optional<process::ProcessExitStatus> Pane::try_wait_for_exit() noexcept {
  return content->try_wait_for_exit();
}

base::FileDescriptor Pane::file_descriptor() const { return content->file_descriptor(); }

base::ProcessId Pane::child_pid() const { return content->child_pid(); }

}  // namespace moe::parent
