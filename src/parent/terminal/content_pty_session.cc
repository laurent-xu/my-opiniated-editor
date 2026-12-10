#include "src/parent/terminal/content_pty_session.h"

#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace moe::parent {
namespace {

std::runtime_error errno_error(std::string const& action) {
  return std::runtime_error(action + ": " + std::strerror(errno));
}

void validate_size(base::TerminalSize const size) {
  int constexpr MAX_UNSIGNED_SHORT = std::numeric_limits<unsigned short>::max();
  if (size.rows <= 0 || size.cols <= 0 || size.rows > MAX_UNSIGNED_SHORT ||
      size.cols > MAX_UNSIGNED_SHORT) {
    throw std::invalid_argument(
        "terminal size rows/cols must be within [1, " + std::to_string(MAX_UNSIGNED_SHORT) +
        "]; actual rows=" + std::to_string(size.rows) + " cols=" + std::to_string(size.cols));
  }
}

winsize to_winsize(base::TerminalSize const size) {
  validate_size(size);
  winsize window_size{};
  window_size.ws_row = static_cast<unsigned short>(size.rows);
  window_size.ws_col = static_cast<unsigned short>(size.cols);
  return window_size;
}

base::ProcessId wait_for_child(base::ProcessId const child_pid, int const options,
                               int& status) noexcept {
  base::ProcessId result;
  do {
    result = base::ProcessId(waitpid(child_pid.value(), &status, options));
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

std::unique_ptr<ContentPtySession> ContentPtySession::start(
    std::vector<std::string> const& command, std::filesystem::path const& working_directory,
    base::TerminalSize const size) {
  if (command.empty()) {
    throw std::invalid_argument("content pty command must not be empty");
  }

  std::string const cwd_string = working_directory.string();
  char const* const cwd_cstr = cwd_string.empty() ? nullptr : cwd_string.c_str();
  std::vector<char*> argv;
  argv.reserve(command.size() + 1U);
  for (std::string const& part : command) {
    argv.push_back(const_cast<char*>(part.c_str()));
  }
  argv.push_back(nullptr);

  int raw_master_fd = -1;
  winsize window_size = to_winsize(size);
  base::ProcessId const child_pid(forkpty(&raw_master_fd, nullptr, nullptr, &window_size));
  if (child_pid.is_error()) {
    throw errno_error("forkpty failed");
  }

  if (child_pid.is_child_process()) {
    if (cwd_cstr != nullptr && chdir(cwd_cstr) != 0) {
      _exit(126);
    }

    execvp(argv[0], argv.data());
    _exit(127);
  }

  std::unique_ptr<ContentPtySession> session(new ContentPtySession(
      Handles{.master_fd = base::OwnedFileDescriptor(base::FileDescriptor(raw_master_fd)),
              .child_pid = child_pid}));
  int const flags = ::fcntl(session->file_descriptor().value(), F_GETFD);
  if (flags < 0 || ::fcntl(session->file_descriptor().value(), F_SETFD, flags | FD_CLOEXEC) != 0) {
    throw errno_error("set FD_CLOEXEC on content pty master failed");
  }
  return session;
}

ContentPtySession::ContentPtySession(Handles handles)
    : master_file_descriptor(std::move(handles.master_fd)), child_process_id(handles.child_pid) {}

ContentPtySession::ContentPtySession(ContentPtySession&& other) noexcept
    : master_file_descriptor(std::move(other.master_file_descriptor)),
      child_process_id(std::exchange(other.child_process_id, base::ProcessId{})) {}

ContentPtySession& ContentPtySession::operator=(ContentPtySession&& other) noexcept {
  if (this != &other) {
    reset();
    master_file_descriptor = std::move(other.master_file_descriptor);
    child_process_id = std::exchange(other.child_process_id, base::ProcessId{});
  }
  return *this;
}

ContentPtySession::~ContentPtySession() { reset(); }

base::ProcessId ContentPtySession::child_pid() const { return child_process_id; }

base::FileDescriptor ContentPtySession::file_descriptor() const {
  return master_file_descriptor.get();
}

void ContentPtySession::write(std::string_view bytes) const {
  while (!bytes.empty()) {
    ssize_t const written =
        ::write(master_file_descriptor.get().value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw errno_error("write to content pty failed");
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

std::optional<std::size_t> ContentPtySession::write_nonblocking_chunk(
    std::string_view const bytes) const {
  if (bytes.empty()) {
    return 0U;
  }
  constexpr std::size_t MAX_CHUNK_BYTES = 2048U;
  int const fd = master_file_descriptor.get().value();
  pollfd writable{.fd = fd, .events = POLLOUT, .revents = 0};
  int const ready = ::poll(&writable, 1, 0);
  if (ready < 0) {
    if (errno == EINTR) {
      return 0U;
    }
    return std::nullopt;
  }
  if (ready == 0) {
    return 0U;
  }
  if ((writable.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
    return std::nullopt;
  }
  if ((writable.revents & POLLOUT) == 0) {
    return 0U;
  }

  int const original_flags = ::fcntl(fd, F_GETFL);
  if (original_flags < 0) {
    return std::nullopt;
  }
  bool const changed_flags = (original_flags & O_NONBLOCK) == 0;
  if (changed_flags && ::fcntl(fd, F_SETFL, original_flags | O_NONBLOCK) != 0) {
    return std::nullopt;
  }

  std::size_t const chunk_len = std::min(bytes.size(), MAX_CHUNK_BYTES);
  ssize_t const written = ::write(fd, bytes.data(), chunk_len);
  int const saved_errno = errno;

  if (changed_flags) {
    static_cast<void>(::fcntl(fd, F_SETFL, original_flags));
  }

  if (written > 0) {
    return static_cast<std::size_t>(written);
  }
  if (written < 0 &&
      (saved_errno == EAGAIN || saved_errno == EWOULDBLOCK || saved_errno == EINTR)) {
    return 0U;
  }
  return std::nullopt;
}

std::optional<std::string> ContentPtySession::read_available() const {
  std::array<char, 4096> buffer{};
  ssize_t const read_count =
      ::read(master_file_descriptor.get().value(), buffer.data(), buffer.size());
  if (read_count > 0) {
    return std::string(buffer.data(), static_cast<std::size_t>(read_count));
  }
  if (read_count == 0 || errno == EIO || errno == EINTR) {
    return std::nullopt;
  }
  throw errno_error("read from content pty failed");
}

void ContentPtySession::resize(base::TerminalSize const size) const {
  winsize window_size = to_winsize(size);
  if (ioctl(master_file_descriptor.get().value(), TIOCSWINSZ, &window_size) != 0) {
    throw errno_error("resize content pty failed");
  }
}

std::optional<process::ProcessExitStatus> ContentPtySession::try_wait_for_exit() noexcept {
  if (!child_process_id.is_valid_parent_process()) {
    return process::ProcessExitStatus::exited(0);
  }

  int status = 0;
  base::ProcessId const result = wait_for_child(child_process_id, WNOHANG, status);
  if (result.is_child_process()) {
    return std::nullopt;
  }
  if (result == child_process_id) {
    child_process_id = base::ProcessId{};
    return process::ProcessExitStatus::from_wait_status(process::ProcessWaitStatus(status));
  }
  if (result.is_error() && errno == ECHILD) {
    child_process_id = base::ProcessId{};
    return process::ProcessExitStatus::exited(0);
  }
  return std::nullopt;
}

void ContentPtySession::reset() noexcept {
  master_file_descriptor.reset();

  if (child_process_id.is_valid_parent_process()) {
    terminate_child_process(child_process_id);
    child_process_id = base::ProcessId{};
  }
}

}  // namespace moe::parent
