#include "src/parent/overlay/path_picker_process.h"

#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "src/process/process_wait_status.h"

namespace moe::parent {
namespace {

std::runtime_error errno_error(std::string const& action) {
  return std::runtime_error(action + ": " + std::strerror(errno));
}

winsize to_winsize(base::TerminalSize const size) {
  int constexpr MAX_UNSIGNED_SHORT = std::numeric_limits<unsigned short>::max();
  if (size.rows <= 0 || size.cols <= 0 || size.rows > MAX_UNSIGNED_SHORT ||
      size.cols > MAX_UNSIGNED_SHORT) {
    throw std::invalid_argument("path picker terminal size is invalid");
  }

  winsize window_size{};
  window_size.ws_row = static_cast<unsigned short>(size.rows);
  window_size.ws_col = static_cast<unsigned short>(size.cols);
  return window_size;
}

std::vector<char*> command_argv(std::vector<std::string> const& command) {
  std::vector<char*> arguments;
  arguments.reserve(command.size() + 1);
  for (std::string const& part : command) {
    arguments.push_back(const_cast<char*>(part.c_str()));
  }
  arguments.push_back(nullptr);
  return arguments;
}

void write_all(base::FileDescriptor const descriptor, std::string_view bytes,
               std::string const& action) {
  while (!bytes.empty()) {
    ssize_t const count = ::write(descriptor.value(), bytes.data(), bytes.size());
    if (count > 0) {
      bytes.remove_prefix(static_cast<std::size_t>(count));
      continue;
    }
    if (count < 0 && errno == EINTR) {
      continue;
    }
    throw errno_error(action);
  }
}

base::ProcessId wait_for_child(base::ProcessId const child_pid, int const options,
                               int& status) noexcept {
  base::ProcessId result;
  do {
    result = base::ProcessId(::waitpid(child_pid.value(), &status, options));
  } while (result.is_error() && errno == EINTR);
  return result;
}

void send_signal(base::ProcessId const child_pid, int const signal_number) noexcept {
  if (::kill(-child_pid.value(), signal_number) != 0) {
    static_cast<void>(::kill(child_pid.value(), signal_number));
  }
}

void terminate_child_process(base::ProcessId const child_pid) noexcept {
  int status = 0;
  base::ProcessId result = wait_for_child(child_pid, WNOHANG, status);
  if (!result.is_child_process()) {
    return;
  }
  send_signal(child_pid, SIGHUP);
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  while (std::chrono::steady_clock::now() < deadline) {
    result = wait_for_child(child_pid, WNOHANG, status);
    if (!result.is_child_process()) {
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  send_signal(child_pid, SIGKILL);
  static_cast<void>(wait_for_child(child_pid, 0, status));
}

}  // namespace

std::unique_ptr<PathPickerProcess> PathPickerProcess::start(std::string fzf_executable,
                                                            std::string prompt,
                                                            base::TerminalSize const size,
                                                            std::size_t const initial_index,
                                                            std::string preview_command,
                                                            bool const tab_delimited_id_column) {
  if (fzf_executable.empty()) {
    throw std::invalid_argument("fzf executable must not be empty");
  }
  if (initial_index == std::numeric_limits<std::size_t>::max()) {
    throw std::invalid_argument("path picker initial index is out of range");
  }

  std::array<int, 2> raw_candidates{-1, -1};
  if (::pipe2(raw_candidates.data(), O_CLOEXEC) != 0) {
    throw errno_error("create path picker candidate pipe");
  }
  base::OwnedFileDescriptor candidate_read{base::FileDescriptor(raw_candidates[0])};
  base::OwnedFileDescriptor candidate_write{base::FileDescriptor(raw_candidates[1])};

  std::array<int, 2> raw_result{-1, -1};
  if (::pipe2(raw_result.data(), O_CLOEXEC) != 0) {
    throw errno_error("create path picker result pipe");
  }
  base::OwnedFileDescriptor result_read{base::FileDescriptor(raw_result[0])};
  base::OwnedFileDescriptor result_write{base::FileDescriptor(raw_result[1])};

  std::vector<std::string> command{
      std::move(fzf_executable),
      "--read0",
      "--print0",
      "--accept-nth={n}",
      "--no-multi",
      "--layout=reverse",
      "--border",
      "--info=inline",
      "--prompt=" + std::move(prompt),
      "--bind=focus:execute-silent(printf '\\033]697;focus;{n}\\007' > /dev/tty)",
  };
  if (tab_delimited_id_column) {
    command.emplace_back("--delimiter=\t");
    command.emplace_back("--with-nth=2..");
  }
  if (!preview_command.empty()) {
    command.emplace_back("--preview=" + std::move(preview_command));
    command.emplace_back("--preview-window=right:45%:wrap");
  }
  if (initial_index > 0U) {
    command.emplace_back("--sync");
    command.emplace_back("--bind=start:pos(" + std::to_string(initial_index + 1U) + ")");
  }
  std::vector<char*> arguments = command_argv(command);

  int raw_master = -1;
  winsize window_size = to_winsize(size);
  base::ProcessId const child_pid(::forkpty(&raw_master, nullptr, nullptr, &window_size));
  if (child_pid.is_error()) {
    throw errno_error("fork path picker");
  }
  if (child_pid.is_child_process()) {
    candidate_write.reset();
    result_read.reset();
    if (::dup2(candidate_read.get().value(), STDIN_FILENO) < 0 ||
        ::dup2(result_write.get().value(), STDOUT_FILENO) < 0) {
      _exit(126);
    }
    candidate_read.reset();
    result_write.reset();

    ::execvp(arguments[0], arguments.data());
    _exit(127);
  }

  candidate_read.reset();
  result_write.reset();
  int const candidate_flags = ::fcntl(candidate_write.get().value(), F_GETFL);
  if (candidate_flags < 0 ||
      ::fcntl(candidate_write.get().value(), F_SETFL, candidate_flags | O_NONBLOCK) != 0) {
    throw errno_error("set O_NONBLOCK on path picker candidate pipe");
  }
  std::unique_ptr<PathPickerProcess> process(
      new PathPickerProcess(base::OwnedFileDescriptor(base::FileDescriptor(raw_master)),
                            std::move(candidate_write), std::move(result_read), child_pid));
  int const flags = ::fcntl(raw_master, F_GETFD);
  if (flags < 0 || ::fcntl(raw_master, F_SETFD, flags | FD_CLOEXEC) != 0) {
    throw errno_error("set FD_CLOEXEC on path picker terminal master");
  }
  return process;
}

PathPickerProcess::PathPickerProcess(base::OwnedFileDescriptor terminal_master_value,
                                     base::OwnedFileDescriptor candidate_input_value,
                                     base::OwnedFileDescriptor result_output_value,
                                     base::ProcessId const child_pid)
    : terminal_master(std::move(terminal_master_value)),
      candidate_input(std::move(candidate_input_value)),
      result_output(std::move(result_output_value)),
      child_process_id(child_pid) {}

PathPickerProcess::~PathPickerProcess() { reset(); }

void PathPickerProcess::write(std::string_view const bytes) const {
  write_all(terminal_master.get(), bytes, "write path picker input");
}

bool PathPickerProcess::try_write(std::string_view bytes) const noexcept {
  if (process_finished || !terminal_master.get().is_valid()) {
    return false;
  }
  while (!bytes.empty()) {
    ssize_t const count = ::write(terminal_master.get().value(), bytes.data(), bytes.size());
    if (count > 0) {
      bytes.remove_prefix(static_cast<std::size_t>(count));
      continue;
    }
    if (count < 0 && errno == EINTR) {
      continue;
    }
    return false;
  }
  return true;
}

void PathPickerProcess::write_candidate_input(std::string_view bytes) const {
  while (!bytes.empty()) {
    std::size_t const written = write_candidate_input_nonblocking(bytes);
    if (written > 0) {
      bytes.remove_prefix(written);
      continue;
    }
    pollfd writable{.fd = candidate_input.get().value(), .events = POLLOUT, .revents = 0};
    int const ready = ::poll(&writable, 1, -1);
    if (ready < 0 && errno != EINTR) {
      throw errno_error("poll path picker candidate input");
    }
  }
}

std::size_t PathPickerProcess::write_candidate_input_nonblocking(
    std::string_view const bytes) const {
  if (bytes.empty() || !candidate_input.get().is_valid()) {
    return 0;
  }
  while (true) {
    ssize_t const count = ::write(candidate_input.get().value(), bytes.data(), bytes.size());
    if (count > 0) {
      return static_cast<std::size_t>(count);
    }
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      return 0;
    }
    throw errno_error("write path picker input");
  }
}

void PathPickerProcess::close_candidate_input() { candidate_input.reset(); }

std::optional<std::string> PathPickerProcess::read_available() const {
  std::array<char, 4096> buffer{};
  ssize_t const count = ::read(terminal_master.get().value(), buffer.data(), buffer.size());
  if (count > 0) {
    return std::string(buffer.data(), static_cast<std::size_t>(count));
  }
  if (count == 0 || errno == EIO || errno == EINTR) {
    return std::nullopt;
  }
  throw errno_error("read path picker terminal");
}

bool PathPickerProcess::refresh_process_state() {
  if (process_finished || !child_process_id.is_valid_parent_process()) {
    return false;
  }

  int status = 0;
  base::ProcessId result;
  do {
    result = base::ProcessId(::waitpid(child_process_id.value(), &status, WNOHANG));
  } while (result.is_error() && errno == EINTR);
  if (result.is_child_process()) {
    return false;
  }
  if (result != child_process_id) {
    if (result.is_error() && errno == ECHILD) {
      child_process_id = base::ProcessId{};
      process_finished = true;
      return true;
    }
    return false;
  }

  child_process_id = base::ProcessId{};
  process_finished = true;
  exit_status = process::ProcessExitStatus::from_wait_status(process::ProcessWaitStatus(status));
  return true;
}

std::string PathPickerProcess::read_result() const {
  std::string bytes;
  std::array<char, 4096> buffer{};
  while (true) {
    ssize_t const count = ::read(result_output.get().value(), buffer.data(), buffer.size());
    if (count > 0) {
      bytes.append(buffer.data(), static_cast<std::size_t>(count));
      continue;
    }
    if (count == 0) {
      return bytes;
    }
    if (errno != EINTR) {
      throw errno_error("read path picker result");
    }
  }
}

void PathPickerProcess::resize(base::TerminalSize const size) const {
  winsize window_size = to_winsize(size);
  if (::ioctl(terminal_master.get().value(), TIOCSWINSZ, &window_size) != 0) {
    throw errno_error("resize path picker terminal");
  }
}

std::optional<base::FileDescriptor> PathPickerProcess::file_descriptor() const {
  if (process_finished) {
    return std::nullopt;
  }
  return terminal_master.get();
}

std::optional<base::FileDescriptor> PathPickerProcess::candidate_input_file_descriptor() const {
  if (!candidate_input.get().is_valid()) {
    return std::nullopt;
  }
  return candidate_input.get();
}

bool PathPickerProcess::finished() const noexcept { return process_finished; }

bool PathPickerProcess::result_succeeded() const noexcept {
  return exit_status.has_value() && exit_status->succeeded();
}

void PathPickerProcess::reset() noexcept {
  terminal_master.reset();
  candidate_input.reset();
  result_output.reset();
  if (!child_process_id.is_valid_parent_process()) {
    return;
  }

  terminate_child_process(child_process_id);
  child_process_id = base::ProcessId{};
}

}  // namespace moe::parent
