#include "src/parent/discussion/discussion_provider_runner.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/base/process_id.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/discussion/discussion_prompt_builder.h"
#include "src/parent/discussion/discussion_turn_parser.h"
#include "src/process/process_exit_status.h"
#include "src/process/process_wait_status.h"

namespace moe::parent {
namespace {

constexpr mode_t SCRATCH_DIR_MODE = 0700;
constexpr mode_t SCRATCH_FILE_MODE = 0600;
constexpr std::size_t MAX_CAPTURED_STREAM_BYTES = std::size_t{4U} * 1024U * 1024U;
constexpr std::size_t MAX_DRAIN_BYTES_PER_PUMP = std::size_t{64U} * 1024U;

bool has_non_empty_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

bool is_user_owned_directory(std::filesystem::path const& path) {
  struct stat info{};
  return ::lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == ::getuid();
}

std::filesystem::path default_scratch_directory() {
  std::filesystem::path base;
  if (char const* const runtime_dir = std::getenv("XDG_RUNTIME_DIR");
      has_non_empty_env(runtime_dir)) {
    std::filesystem::path const candidate(runtime_dir);
    if (is_user_owned_directory(candidate)) {
      base = candidate;
    }
  }
  if (base.empty()) {
    std::error_code error;
    base = std::filesystem::temp_directory_path(error);
    if (error != std::error_code{} || base.empty()) {
      base = "/tmp";
    }
  }
  return base / ("moe-discussion-" + std::to_string(::getuid()));
}

std::filesystem::path create_private_temp_file(std::filesystem::path const& directory,
                                               std::string_view const prefix,
                                               std::string_view bytes) {
  std::filesystem::create_directories(directory);
  if (!is_user_owned_directory(directory)) {
    throw std::runtime_error("discussion scratch directory is not owned by current user: " +
                             directory.string());
  }
  static_cast<void>(::chmod(directory.c_str(), SCRATCH_DIR_MODE));

  std::string temp_template = (directory / (std::string(prefix) + "XXXXXX")).string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw std::runtime_error(std::string("failed to create discussion scratch file: ") +
                             std::strerror(errno));
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
  if (::fchmod(owned.get().value(), SCRATCH_FILE_MODE) != 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove(temp_template, remove_error);
    throw std::runtime_error(std::string("failed to chmod discussion scratch file: ") +
                             std::strerror(saved));
  }
  while (!bytes.empty()) {
    ssize_t const written = ::write(owned.get().value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      int const saved = errno;
      std::error_code remove_error;
      std::filesystem::remove(temp_template, remove_error);
      throw std::runtime_error(std::string("failed to write discussion scratch file: ") +
                               std::strerror(saved));
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
  return {temp_template};
}

std::optional<std::string> read_file_if_present(std::filesystem::path const& path) {
  std::error_code error;
  if (!std::filesystem::exists(path, error) || error != std::error_code{}) {
    return std::nullopt;
  }
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return std::nullopt;
  }
  std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (input.bad()) {
    return std::nullopt;
  }
  return contents;
}

void set_nonblocking(base::FileDescriptor const fd) {
  int const flags = ::fcntl(fd.value(), F_GETFL, 0);
  if (flags < 0) {
    throw std::system_error(errno, std::generic_category(), "fcntl F_GETFL");
  }
  if (::fcntl(fd.value(), F_SETFL, flags | O_NONBLOCK) != 0) {
    throw std::system_error(errno, std::generic_category(), "fcntl F_SETFL O_NONBLOCK");
  }
}

std::vector<char*> build_exec_argv(std::vector<std::string> const& command) {
  std::vector<char*> result;
  result.reserve(command.size() + 1U);
  for (std::string const& part : command) {
    result.push_back(const_cast<char*>(part.c_str()));
  }
  result.push_back(nullptr);
  return result;
}

std::string format_timeout_seconds_arg(std::chrono::milliseconds const timeout) {
  auto const seconds =
      std::max<std::int64_t>(1, std::chrono::duration_cast<std::chrono::seconds>(timeout).count());
  return std::to_string(seconds) + "s";
}

struct SingleAttemptResult {
  std::optional<std::string> response_text = std::nullopt;
  std::optional<DiscussionTurnFailureInput> failure = std::nullopt;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
  bool timed_out = false;
  bool canceled = false;
};

SingleAttemptResult run_single_provider_attempt(AgentProvider const provider,
                                                DiscussionLocation const& location,
                                                std::string_view const prompt,
                                                DiscussionProviderCommandConfig const& config,
                                                std::atomic<bool> const* const cancel_flag) {
  BuiltProviderTurnCommand built = build_provider_turn_command(provider, location, prompt, config);
  struct CleanupGuard {
    BuiltProviderTurnCommand const& ref;
    ~CleanupGuard() { cleanup_built_turn_command_files(ref); }
  } const cleanup_guard{built};

  DiscussionSubprocess process =
      DiscussionSubprocess::start(built.argv, location.workspace_path, built.stdin_payload);
  SubprocessRunOutcome const outcome =
      process.wait_for_completion(config.turn_timeout, cancel_flag);

  SingleAttemptResult attempt;
  attempt.stderr_diagnostics = outcome.stderr_bytes;
  attempt.tool_denial_detected = detect_tool_denial_in_stderr(outcome.stderr_bytes);
  attempt.timed_out = outcome.timed_out;
  attempt.canceled = outcome.canceled;

  if (outcome.canceled) {
    return attempt;
  }
  if (outcome.timed_out) {
    attempt.failure = DiscussionTurnFailureInput{
        .message = std::string(agent_provider_display_name(provider)) + " turn timed out",
        .stderr_diagnostics = outcome.stderr_bytes,
        .blocking_tool_denial = false,
    };
    return attempt;
  }

  std::optional<std::string> last_message_contents;
  if (built.last_message_output_path.has_value()) {
    last_message_contents = read_file_if_present(*built.last_message_output_path);
  }
  std::optional<std::string_view> const last_message_view =
      last_message_contents.has_value() ? std::optional<std::string_view>(*last_message_contents)
                                        : std::nullopt;

  ProviderResponseExtraction extraction = extract_provider_response(ProviderResponseInput{
      .provider = provider,
      .stdout_bytes = outcome.stdout_bytes,
      .stderr_bytes = outcome.stderr_bytes,
      .last_message_file_bytes = last_message_view,
  });
  attempt.stderr_diagnostics = extraction.stderr_diagnostics;
  attempt.tool_denial_detected = extraction.tool_denial_detected;

  bool const exited_ok = outcome.exit_status.has_value() && outcome.exit_status->succeeded();
  if (!exited_ok) {
    std::string detail = std::string(agent_provider_display_name(provider)) + " exited abnormally";
    if (outcome.exit_status.has_value()) {
      detail += " (exit status " + std::to_string(outcome.exit_status->value()) + ")";
    }
    if (extraction.provider_error.has_value()) {
      detail += ": " + *extraction.provider_error;
    } else if (!extraction.stderr_diagnostics.empty()) {
      detail += ": " + extraction.stderr_diagnostics;
    }
    attempt.failure = DiscussionTurnFailureInput{
        .message = std::move(detail),
        .stderr_diagnostics = extraction.stderr_diagnostics,
        .blocking_tool_denial = extraction.tool_denial_detected,
    };
    return attempt;
  }

  if (extraction.provider_error.has_value() || !extraction.response_text.has_value()) {
    attempt.failure = DiscussionTurnFailureInput{
        .message = extraction.provider_error.value_or("provider returned no response"),
        .stderr_diagnostics = extraction.stderr_diagnostics,
        .blocking_tool_denial = extraction.blocking_tool_denial,
    };
    return attempt;
  }

  attempt.response_text = std::move(extraction.response_text);
  return attempt;
}

}  // namespace

BuiltProviderTurnCommand build_provider_turn_command(
    AgentProvider const provider, DiscussionLocation const& location, std::string_view const prompt,
    DiscussionProviderCommandConfig const& config) {
  if (prompt.empty()) {
    throw std::invalid_argument("discussion turn prompt must not be empty");
  }
  std::vector<std::string> base_command = agent_launch_command(provider, config.commands);
  std::filesystem::path const scratch_dir = config.scratch_directory.has_value()
                                                ? *config.scratch_directory
                                                : default_scratch_directory();

  BuiltProviderTurnCommand built;
  built.argv = std::move(base_command);

  switch (provider) {
    case AgentProvider::CODEX: {
      std::filesystem::path const last_msg_path =
          create_private_temp_file(scratch_dir, "codex-last-", "");
      built.argv.emplace_back("exec");
      built.argv.emplace_back("--sandbox");
      built.argv.emplace_back("read-only");
      built.argv.emplace_back("--ephemeral");
      built.argv.emplace_back("-C");
      built.argv.push_back(location.workspace_path.string());
      if (!location.is_git_repository) {
        built.argv.emplace_back("--skip-git-repo-check");
      }
      built.argv.emplace_back("--json");
      built.argv.emplace_back("-c");
      built.argv.emplace_back(R"(approval_policy="never")");
      built.argv.emplace_back("-o");
      built.argv.push_back(last_msg_path.string());
      built.argv.emplace_back("-");
      built.stdin_payload = std::string(prompt);
      built.last_message_output_path = last_msg_path;
      built.cleanup_files.push_back(last_msg_path);
      return built;
    }
    case AgentProvider::ANTIGRAVITY: {
      built.argv.emplace_back("--mode");
      built.argv.emplace_back("plan");
      built.argv.emplace_back("--output-format");
      built.argv.emplace_back("stream-json");
      built.argv.emplace_back("--print-timeout");
      built.argv.push_back(format_timeout_seconds_arg(config.turn_timeout));
      if (config.agy_readonly_settings_path.has_value() &&
          !config.agy_readonly_settings_path->empty()) {
        built.argv.emplace_back("--settings");
        built.argv.push_back(config.agy_readonly_settings_path->string());
      }
      built.argv.emplace_back("-p");
      bool const has_nul = prompt.find('\0') != std::string_view::npos;
      if (prompt.size() > MAX_EXECVE_AGENT_PROMPT_BYTES || has_nul) {
        std::filesystem::path const prompt_file =
            create_private_temp_file(scratch_dir, "agy-prompt-", prompt);
        built.argv.push_back("Read and follow the full discussion prompt stored in: " +
                             prompt_file.string());
        built.cleanup_files.push_back(prompt_file);
      } else {
        built.argv.emplace_back(prompt);
      }
      return built;
    }
    case AgentProvider::CLAUDE_CODE: {
      built.argv.emplace_back("-p");
      built.argv.emplace_back("--output-format");
      built.argv.emplace_back("json");
      built.argv.emplace_back("--permission-mode");
      built.argv.emplace_back("plan");
      built.stdin_payload = std::string(prompt);
      return built;
    }
  }
  throw std::invalid_argument("unknown discussion provider");
}

void cleanup_built_turn_command_files(BuiltProviderTurnCommand const& built) noexcept {
  for (std::filesystem::path const& path : built.cleanup_files) {
    std::error_code remove_error;
    std::filesystem::remove(path, remove_error);
  }
}

DiscussionSubprocess::DiscussionSubprocess(base::ProcessId const child_pid_value,
                                           base::OwnedFileDescriptor stdin_fd_value,
                                           base::OwnedFileDescriptor stdout_fd_value,
                                           base::OwnedFileDescriptor stderr_fd_value,
                                           std::string stdin_buffer_value)
    : child_pid(child_pid_value),
      process_group_pid(child_pid_value),
      stdin_fd(std::move(stdin_fd_value)),
      stdout_fd(std::move(stdout_fd_value)),
      stderr_fd(std::move(stderr_fd_value)),
      stdin_buffer(std::move(stdin_buffer_value)) {}

DiscussionSubprocess::DiscussionSubprocess(DiscussionSubprocess&& other) noexcept
    : child_pid(std::exchange(other.child_pid, base::ProcessId{})),
      process_group_pid(std::exchange(other.process_group_pid, base::ProcessId{})),
      stdin_fd(std::move(other.stdin_fd)),
      stdout_fd(std::move(other.stdout_fd)),
      stderr_fd(std::move(other.stderr_fd)),
      stdin_buffer(std::move(other.stdin_buffer)),
      stdin_offset(std::exchange(other.stdin_offset, 0U)),
      stdout_buffer(std::move(other.stdout_buffer)),
      stderr_buffer(std::move(other.stderr_buffer)),
      reaped_status(std::exchange(other.reaped_status, std::nullopt)),
      canceled(std::exchange(other.canceled, false)) {}

DiscussionSubprocess& DiscussionSubprocess::operator=(DiscussionSubprocess&& other) noexcept {
  if (this == &other) {
    return *this;
  }
  cleanup_owned_process();
  child_pid = std::exchange(other.child_pid, base::ProcessId{});
  process_group_pid = std::exchange(other.process_group_pid, base::ProcessId{});
  stdin_fd = std::move(other.stdin_fd);
  stdout_fd = std::move(other.stdout_fd);
  stderr_fd = std::move(other.stderr_fd);
  stdin_buffer = std::move(other.stdin_buffer);
  stdin_offset = std::exchange(other.stdin_offset, 0U);
  stdout_buffer = std::move(other.stdout_buffer);
  stderr_buffer = std::move(other.stderr_buffer);
  reaped_status = std::exchange(other.reaped_status, std::nullopt);
  canceled = std::exchange(other.canceled, false);
  return *this;
}

void DiscussionSubprocess::cleanup_owned_process() noexcept {
  bool const has_live_group =
      process_group_pid.is_valid_parent_process() &&
      (!reaped_status.has_value() || stdout_fd.valid() || stderr_fd.valid());
  if (has_live_group) {
    terminate_process_group(SIGKILL);
  }
  if (child_pid.is_valid_parent_process() && !reaped_status.has_value()) {
    reap_blocking();
  }
  stdin_fd.reset();
  stdout_fd.reset();
  stderr_fd.reset();
  child_pid = base::ProcessId{};
  process_group_pid = base::ProcessId{};
}

DiscussionSubprocess::~DiscussionSubprocess() { cleanup_owned_process(); }

DiscussionSubprocess DiscussionSubprocess::start(std::vector<std::string> const& argv,
                                                 std::filesystem::path const& working_directory,
                                                 std::optional<std::string> stdin_payload) {
  if (argv.empty() || argv.front().empty()) {
    throw std::invalid_argument("subprocess argv must not be empty");
  }

  std::array<int, 2> stdin_pair{-1, -1};
  std::array<int, 2> stdout_pipe{-1, -1};
  std::array<int, 2> stderr_pipe{-1, -1};

  // Use a local stream socketpair for stdin so parent writes pass MSG_NOSIGNAL without depending
  // on process-global SIGPIPE disposition.
  if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, stdin_pair.data()) != 0) {
    throw std::system_error(errno, std::generic_category(), "create subprocess stdin socketpair");
  }
  base::OwnedFileDescriptor child_stdin_read{base::FileDescriptor(stdin_pair[0])};
  base::OwnedFileDescriptor parent_stdin_write{base::FileDescriptor(stdin_pair[1])};

  if (::pipe2(stdout_pipe.data(), O_CLOEXEC) != 0) {
    throw std::system_error(errno, std::generic_category(), "create subprocess stdout pipe");
  }
  base::OwnedFileDescriptor parent_stdout_read{base::FileDescriptor(stdout_pipe[0])};
  base::OwnedFileDescriptor child_stdout_write{base::FileDescriptor(stdout_pipe[1])};

  if (::pipe2(stderr_pipe.data(), O_CLOEXEC) != 0) {
    throw std::system_error(errno, std::generic_category(), "create subprocess stderr pipe");
  }
  base::OwnedFileDescriptor parent_stderr_read{base::FileDescriptor(stderr_pipe[0])};
  base::OwnedFileDescriptor child_stderr_write{base::FileDescriptor(stderr_pipe[1])};

  base::ProcessId const pid(::fork());
  if (pid.is_error()) {
    throw std::system_error(errno, std::generic_category(), "fork discussion subprocess");
  }
  if (pid.is_child_process()) {
    static_cast<void>(::setpgid(0, 0));
    parent_stdin_write.reset();
    parent_stdout_read.reset();
    parent_stderr_read.reset();

    if (::dup2(child_stdin_read.get().value(), STDIN_FILENO) < 0 ||
        ::dup2(child_stdout_write.get().value(), STDOUT_FILENO) < 0 ||
        ::dup2(child_stderr_write.get().value(), STDERR_FILENO) < 0) {
      ::_exit(126);
    }
    child_stdin_read.reset();
    child_stdout_write.reset();
    child_stderr_write.reset();

    if (!working_directory.empty() && ::chdir(working_directory.c_str()) != 0) {
      ::_exit(126);
    }
    std::vector<char*> exec_argv = build_exec_argv(argv);
    ::execvp(exec_argv[0], exec_argv.data());
    ::_exit(127);
  }

  // Ensure the child's process group is established and transfer ownership immediately so any
  // post-fork setup error still kills and reaps the child via ~DiscussionSubprocess().
  static_cast<void>(::setpgid(pid.value(), pid.value()));
  child_stdin_read.reset();
  child_stdout_write.reset();
  child_stderr_write.reset();

  std::string buffer;
  if (stdin_payload.has_value() && !stdin_payload->empty()) {
    buffer = std::move(*stdin_payload);
  } else {
    parent_stdin_write.reset();
  }
  DiscussionSubprocess process(pid, std::move(parent_stdin_write), std::move(parent_stdout_read),
                               std::move(parent_stderr_read), std::move(buffer));
  if (process.stdin_fd.valid()) {
    static_cast<void>(::shutdown(process.stdin_fd.get().value(), SHUT_RD));
    set_nonblocking(process.stdin_fd.get());
  }
  set_nonblocking(process.stdout_fd.get());
  set_nonblocking(process.stderr_fd.get());
  return process;
}

std::vector<base::FileDescriptor> DiscussionSubprocess::poll_descriptors() const {
  std::vector<base::FileDescriptor> fds;
  if (stdin_fd.valid()) {
    fds.push_back(stdin_fd.get());
  }
  if (stdout_fd.valid()) {
    fds.push_back(stdout_fd.get());
  }
  if (stderr_fd.valid()) {
    fds.push_back(stderr_fd.get());
  }
  return fds;
}

void DiscussionSubprocess::pump_io() {
  if (stdin_fd.valid()) {
    std::size_t bytes_sent = 0U;
    while (stdin_offset < stdin_buffer.size() && bytes_sent < MAX_DRAIN_BYTES_PER_PUMP) {
      std::size_t const chunk_len =
          std::min(stdin_buffer.size() - stdin_offset, MAX_DRAIN_BYTES_PER_PUMP - bytes_sent);
      ssize_t const written = ::send(stdin_fd.get().value(), stdin_buffer.data() + stdin_offset,
                                     chunk_len, MSG_NOSIGNAL);
      if (written > 0) {
        stdin_offset += static_cast<std::size_t>(written);
        bytes_sent += static_cast<std::size_t>(written);
        continue;
      }
      if (written < 0 && errno == EINTR) {
        continue;
      }
      if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        break;
      }
      // Broken pipe or write error: close stdin cleanly without raising SIGPIPE.
      stdin_fd.reset();
      break;
    }
    if (stdin_fd.valid() && stdin_offset >= stdin_buffer.size()) {
      stdin_fd.reset();
    }
  }

  auto drain_stream = [](base::OwnedFileDescriptor& fd, std::string& dest) {
    if (!fd.valid()) {
      return;
    }
    std::array<char, 4096> chunk{};
    std::size_t bytes_drained = 0U;
    while (bytes_drained < MAX_DRAIN_BYTES_PER_PUMP) {
      ssize_t const count = ::read(fd.get().value(), chunk.data(), chunk.size());
      if (count > 0) {
        auto const read_size = static_cast<std::size_t>(count);
        bytes_drained += read_size;
        std::size_t const available =
            dest.size() < MAX_CAPTURED_STREAM_BYTES ? MAX_CAPTURED_STREAM_BYTES - dest.size() : 0U;
        if (available > 0U) {
          dest.append(chunk.data(), std::min(available, read_size));
        }
        continue;
      }
      if (count == 0) {
        fd.reset();
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      fd.reset();
      break;
    }
  };

  drain_stream(stdout_fd, stdout_buffer);
  drain_stream(stderr_fd, stderr_buffer);
}

bool DiscussionSubprocess::try_reap() {
  if (reaped_status.has_value() || !child_pid.is_valid_parent_process()) {
    return true;
  }
  int wait_status = 0;
  base::ProcessId waited;
  do {
    waited = base::ProcessId(::waitpid(child_pid.value(), &wait_status, WNOHANG));
  } while (waited.is_error() && errno == EINTR);
  if (waited == child_pid) {
    reaped_status =
        process::ProcessExitStatus::from_wait_status(process::ProcessWaitStatus(wait_status));
    return true;
  }
  return false;
}

void DiscussionSubprocess::terminate_process_group(int const signal_number) noexcept {
  if (!process_group_pid.is_valid_parent_process()) {
    return;
  }
  static_cast<void>(::kill(-process_group_pid.value(), signal_number));
}

void DiscussionSubprocess::reap_blocking() noexcept {
  if (reaped_status.has_value() || !child_pid.is_valid_parent_process()) {
    return;
  }
  int wait_status = 0;
  base::ProcessId waited;
  do {
    waited = base::ProcessId(::waitpid(child_pid.value(), &wait_status, 0));
  } while (waited.is_error() && errno == EINTR);
  if (waited == child_pid) {
    reaped_status =
        process::ProcessExitStatus::from_wait_status(process::ProcessWaitStatus(wait_status));
  }
}

void DiscussionSubprocess::request_cancel(std::chrono::milliseconds const grace_period) {
  canceled = true;
  stdin_fd.reset();
  bool const group_active = process_group_pid.is_valid_parent_process() &&
                            (!reaped_status.has_value() || stdout_fd.valid() || stderr_fd.valid());
  if (!group_active) {
    return;
  }
  terminate_process_group(SIGTERM);
  auto const deadline = std::chrono::steady_clock::now() + grace_period;
  while (std::chrono::steady_clock::now() < deadline) {
    pump_io();
    if (try_reap() && !stdout_fd.valid() && !stderr_fd.valid()) {
      return;
    }
    ::poll(nullptr, 0, 10);
  }
  terminate_process_group(SIGKILL);
  if (!reaped_status.has_value()) {
    reap_blocking();
  }
  pump_io();
  stdout_fd.reset();
  stderr_fd.reset();
}

SubprocessRunOutcome DiscussionSubprocess::wait_for_completion(
    std::chrono::milliseconds const timeout, std::atomic<bool> const* const cancel_flag) {
  auto const deadline = std::chrono::steady_clock::now() + timeout;
  bool timed_out = false;

  while (true) {
    pump_io();
    bool const reaped = try_reap();
    if (reaped && !stdout_fd.valid() && !stderr_fd.valid()) {
      break;
    }

    if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
      request_cancel();
      break;
    }

    auto const now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      timed_out = true;
      request_cancel();
      canceled = false;
      break;
    }

    std::vector<pollfd> pfds;
    if (stdin_fd.valid()) {
      pfds.push_back(pollfd{.fd = stdin_fd.get().value(), .events = POLLOUT, .revents = 0});
    }
    if (stdout_fd.valid()) {
      pfds.push_back(pollfd{.fd = stdout_fd.get().value(), .events = POLLIN, .revents = 0});
    }
    if (stderr_fd.valid()) {
      pfds.push_back(pollfd{.fd = stderr_fd.get().value(), .events = POLLIN, .revents = 0});
    }

    auto const remaining_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    int const wait_ms = static_cast<int>(std::clamp<std::int64_t>(remaining_ms, 1, 25));
    if (pfds.empty()) {
      if (reaped) {
        break;
      }
      ::poll(nullptr, 0, wait_ms);
    } else {
      static_cast<void>(::poll(pfds.data(), pfds.size(), wait_ms));
    }
  }

  return SubprocessRunOutcome{
      .exit_status = reaped_status,
      .stdout_bytes = std::move(stdout_buffer),
      .stderr_bytes = std::move(stderr_buffer),
      .timed_out = timed_out,
      .canceled = canceled,
  };
}

DiscussionTurnExecutionResult execute_discussion_turn(
    AgentProvider const provider, DiscussionLocation const& location, std::string_view const prompt,
    std::uint32_t const turn_number, DiscussionProviderCommandConfig const& config,
    std::atomic<bool> const* const cancel_flag,
    std::function<std::optional<std::string>(ParsedDiscussionTurnPayload const&)> const&
        semantic_validator) {
  SingleAttemptResult first =
      run_single_provider_attempt(provider, location, prompt, config, cancel_flag);
  if (first.canceled) {
    return DiscussionTurnExecutionResult{
        .stderr_diagnostics = std::move(first.stderr_diagnostics),
        .tool_denial_detected = first.tool_denial_detected,
        .canceled = true,
    };
  }
  if (first.failure.has_value() || !first.response_text.has_value()) {
    return DiscussionTurnExecutionResult{
        .failure = std::move(first.failure),
        .stderr_diagnostics = std::move(first.stderr_diagnostics),
        .tool_denial_detected = first.tool_denial_detected,
        .timed_out = first.timed_out,
    };
  }

  auto parse_and_validate =
      [&](std::string_view const response_text) -> ParsedDiscussionTurnResult {
    ParsedDiscussionTurnResult result =
        parse_discussion_turn_trailer(provider, response_text, turn_number);
    if (result.payload.has_value() && semantic_validator) {
      if (std::optional<std::string> semantic_error = semantic_validator(*result.payload);
          semantic_error.has_value()) {
        return {.payload = std::nullopt, .error = std::move(semantic_error)};
      }
    }
    return result;
  };

  ParsedDiscussionTurnResult parsed = parse_and_validate(*first.response_text);
  if (parsed.payload.has_value()) {
    return DiscussionTurnExecutionResult{
        .payload = std::move(parsed.payload),
        .stderr_diagnostics = std::move(first.stderr_diagnostics),
        .tool_denial_detected = first.tool_denial_detected,
    };
  }

  // Single automatic format/contract-repair retry on structured trailer validation failure.
  std::string const repair_prompt = build_discussion_repair_prompt(DiscussionRepairPromptInput{
      .previous_response = *first.response_text,
      .parse_error = parsed.error.value_or("invalid structured trailer"),
  });
  SingleAttemptResult repair =
      run_single_provider_attempt(provider, location, repair_prompt, config, cancel_flag);

  std::string combined_stderr = first.stderr_diagnostics;
  if (!repair.stderr_diagnostics.empty()) {
    if (!combined_stderr.empty()) {
      combined_stderr.push_back('\n');
    }
    combined_stderr.append(repair.stderr_diagnostics);
  }
  bool const any_tool_denial = first.tool_denial_detected || repair.tool_denial_detected;

  if (repair.canceled) {
    return DiscussionTurnExecutionResult{
        .stderr_diagnostics = std::move(combined_stderr),
        .tool_denial_detected = any_tool_denial,
        .used_repair_retry = true,
        .canceled = true,
    };
  }
  if (repair.failure.has_value() || !repair.response_text.has_value()) {
    return DiscussionTurnExecutionResult{
        .failure = std::move(repair.failure),
        .stderr_diagnostics = std::move(combined_stderr),
        .tool_denial_detected = any_tool_denial,
        .used_repair_retry = true,
        .timed_out = repair.timed_out,
    };
  }

  ParsedDiscussionTurnResult reparsed = parse_and_validate(*repair.response_text);
  if (reparsed.payload.has_value()) {
    return DiscussionTurnExecutionResult{
        .payload = std::move(reparsed.payload),
        .stderr_diagnostics = std::move(combined_stderr),
        .tool_denial_detected = any_tool_denial,
        .used_repair_retry = true,
    };
  }

  return DiscussionTurnExecutionResult{
      .failure =
          DiscussionTurnFailureInput{
              .message = "structured trailer invalid after repair retry: " +
                         reparsed.error.value_or("parse failure"),
              .stderr_diagnostics = combined_stderr,
              .blocking_tool_denial = any_tool_denial,
          },
      .stderr_diagnostics = std::move(combined_stderr),
      .tool_denial_detected = any_tool_denial,
      .used_repair_retry = true,
  };
}

void run_discussion_until_idle(Discussion& discussion,
                               DiscussionProviderCommandConfig const& config,
                               std::function<DiscussionTimestamp()> const& clock,
                               std::atomic<bool> const* const cancel_flag) {
  while (true) {
    std::optional<DiscussionDispatchPlan> const plan = next_discussion_dispatch(discussion);
    if (!plan.has_value()) {
      break;
    }
    DiscussionTimestamp const dispatch_time = clock();
    mark_turn_dispatched(discussion, *plan, dispatch_time);
    DiscussionTurnExecutionResult result;
    try {
      std::string const prompt =
          build_discussion_turn_prompt(discussion, plan->provider, plan->role, plan->turn_number);
      auto const validator = [&](ParsedDiscussionTurnPayload const& payload) {
        return validate_turn_payload_for_dispatch(discussion, plan->role, payload);
      };
      result = execute_discussion_turn(plan->provider, discussion.location, prompt,
                                       plan->turn_number, config, cancel_flag, validator);
    } catch (std::exception const& err) {
      apply_discussion_turn_failure(discussion,
                                    DiscussionTurnFailureInput{
                                        .message = std::string("turn setup failed: ") + err.what(),
                                        .stderr_diagnostics = {},
                                        .blocking_tool_denial = false,
                                    },
                                    clock());
      break;
    }
    DiscussionTimestamp const finish_time = clock();

    if (result.canceled) {
      cancel_active_discussion_turn(discussion, finish_time);
      break;
    }
    if (result.failure.has_value() || !result.payload.has_value()) {
      apply_discussion_turn_failure(discussion,
                                    result.failure.value_or(DiscussionTurnFailureInput{
                                        .message = "turn produced no payload",
                                        .stderr_diagnostics = result.stderr_diagnostics,
                                        .blocking_tool_denial = result.tool_denial_detected,
                                    }),
                                    finish_time);
      break;
    }

    apply_discussion_turn(discussion,
                          DiscussionTurnCommitInput{
                              .provider = plan->provider,
                              .role = plan->role,
                              .payload = std::move(*result.payload),
                              .stderr_diagnostics = std::move(result.stderr_diagnostics),
                              .tool_denial_detected = result.tool_denial_detected,
                              .dispatched_nudge_sequence = plan->max_nudge_sequence,
                          },
                          finish_time);
  }
}

}  // namespace moe::parent
