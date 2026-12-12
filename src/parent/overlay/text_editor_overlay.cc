#include "src/parent/overlay/text_editor_overlay.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "src/parent/terminal/content_pty_session.h"
#include "src/parent/terminal/screen/terminal_screen.h"
#include "src/process/process_exit_status.h"

namespace moe::parent {
namespace {

void validate_size(base::TerminalSize const size) {
  int constexpr MAX_UNSIGNED_SHORT = std::numeric_limits<unsigned short>::max();
  if (size.rows <= 0 || size.cols <= 0 || size.rows > MAX_UNSIGNED_SHORT ||
      size.cols > MAX_UNSIGNED_SHORT) {
    throw std::invalid_argument("text editor overlay terminal size is invalid");
  }
}

std::filesystem::path temp_file_directory() {
  if (char const* const xdg_runtime = std::getenv("XDG_RUNTIME_DIR");
      xdg_runtime != nullptr && xdg_runtime[0] != '\0') {
    std::filesystem::path const dir =
        std::filesystem::path(xdg_runtime) / ("moe-shell-" + std::to_string(::geteuid()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (!ec) {
      ::chmod(dir.c_str(), 0700);
      return dir;
    }
  }
  return {"/tmp"};
}

void write_all_fd(int const fd, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(fd, bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw std::runtime_error(std::string("failed to write search editor temp file: ") +
                               std::strerror(errno));
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

std::filesystem::path create_temp_file_with_content(std::string_view const initial_text) {
  std::filesystem::path const dir = temp_file_directory();
  std::string tmpl = (dir / "moe-search-edit-XXXXXX").string();
  std::vector<char> mutable_path(tmpl.begin(), tmpl.end());
  mutable_path.push_back('\0');
  int const fd = ::mkstemp(mutable_path.data());
  if (fd < 0) {
    throw std::runtime_error(std::string("failed to create search editor temp file: ") +
                             std::strerror(errno));
  }
  std::filesystem::path result(mutable_path.data());
  try {
    ::fchmod(fd, 0600);
    if (!initial_text.empty()) {
      write_all_fd(fd, initial_text);
    }
    ::close(fd);
  } catch (...) {
    ::close(fd);
    std::error_code ec;
    std::filesystem::remove(result, ec);
    throw;
  }
  return result;
}

std::string normalize_editor_result(std::string raw) {
  std::string normalized;
  normalized.reserve(raw.size());
  for (std::size_t index = 0U; index < raw.size(); ++index) {
    if (raw[index] == '\r') {
      if (index + 1U < raw.size() && raw[index + 1U] == '\n') {
        ++index;
      }
      normalized.push_back('\n');
    } else {
      normalized.push_back(raw[index]);
    }
  }
  if (!normalized.empty() && normalized.back() == '\n') {
    normalized.pop_back();
  }
  return normalized;
}

}  // namespace

std::unique_ptr<TextEditorOverlay> TextEditorOverlay::start(
    std::string editor_executable, std::string_view const initial_text,
    std::filesystem::path const& working_directory, base::TerminalSize const size) {
  if (editor_executable.empty()) {
    throw std::invalid_argument("editor executable must not be empty");
  }
  validate_size(size);
  std::filesystem::path temp_file = create_temp_file_with_content(initial_text);
  try {
    std::vector<std::string> command{editor_executable};
    std::string const exe_name = std::filesystem::path(editor_executable).filename().string();
    if (exe_name == "nvim" || exe_name == "vim") {
      command.emplace_back("-n");
    }
    command.push_back(temp_file.string());
    std::unique_ptr<ContentPtySession> pty =
        ContentPtySession::start(command, working_directory, size);
    return std::unique_ptr<TextEditorOverlay>(new TextEditorOverlay(
        std::move(pty), std::move(editor_executable), std::move(temp_file), size));
  } catch (...) {
    std::error_code ec;
    std::filesystem::remove(temp_file, ec);
    throw;
  }
}

TextEditorOverlay::TextEditorOverlay(std::unique_ptr<ContentPtySession> session_value,
                                     std::string editor_executable,
                                     std::filesystem::path temp_file_path,
                                     base::TerminalSize const size)
    : session(std::move(session_value)),
      editor_command(std::move(editor_executable)),
      temp_path(std::move(temp_file_path)),
      terminal_size(size),
      terminal_screen(std::make_unique<TerminalScreen>(size)) {}

TextEditorOverlay::~TextEditorOverlay() {
  session = nullptr;
  if (!temp_path.empty()) {
    std::error_code ec;
    std::filesystem::remove(temp_path, ec);
  }
}

void TextEditorOverlay::write_input(std::string_view const bytes) {
  if (session != nullptr && !process_finished) {
    session->write(bytes);
  }
}

bool TextEditorOverlay::read_process_output() {
  if (session == nullptr) {
    return false;
  }
  std::optional<std::string> const output = session->read_available();
  if (!output.has_value()) {
    return false;
  }
  terminal_screen->ingest(*output);
  pending_output.append(*output);
  return true;
}

std::optional<std::string> TextEditorOverlay::take_pending_output() {
  if (pending_output.empty()) {
    return std::nullopt;
  }
  std::string out = std::move(pending_output);
  pending_output.clear();
  return out;
}

bool TextEditorOverlay::refresh_process_state() {
  if (process_finished || session == nullptr) {
    return false;
  }
  std::optional<process::ProcessExitStatus> const status = session->try_wait_for_exit();
  if (!status.has_value()) {
    return false;
  }
  process_finished = true;
  process_exit_code = status->value();
  if (status->succeeded()) {
    read_edited_file();
  }
  return true;
}

void TextEditorOverlay::resize(base::TerminalSize const size) {
  validate_size(size);
  if (size.rows == terminal_size.rows && size.cols == terminal_size.cols) {
    return;
  }
  terminal_size = size;
  terminal_screen->resize(size);
  if (session != nullptr && !process_finished) {
    session->resize(size);
  }
}

std::optional<base::FileDescriptor> TextEditorOverlay::process_file_descriptor() const {
  if (session == nullptr || process_finished) {
    return std::nullopt;
  }
  return session->file_descriptor();
}

std::string TextEditorOverlay::redraw_output() const { return terminal_screen->render_snapshot(); }

bool TextEditorOverlay::bracketed_paste_enabled() const noexcept {
  return terminal_screen->bracketed_paste_enabled();
}

bool TextEditorOverlay::finished() const noexcept { return process_finished; }

std::optional<int> TextEditorOverlay::exit_code() const noexcept { return process_exit_code; }

std::string const& TextEditorOverlay::executable() const noexcept { return editor_command; }

std::optional<std::string> const& TextEditorOverlay::edited_text() const noexcept {
  return result_text;
}

std::filesystem::path const& TextEditorOverlay::temp_file_path() const noexcept {
  return temp_path;
}

void TextEditorOverlay::read_edited_file() {
  std::ifstream input(temp_path, std::ios::binary);
  if (!input.is_open()) {
    return;
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  result_text = normalize_editor_result(buffer.str());
}

}  // namespace moe::parent
