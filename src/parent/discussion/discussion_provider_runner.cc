#include "src/parent/discussion/discussion_provider_runner.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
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
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/base/ascii_whitespace.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/base/private_temp_file.h"
#include "src/base/process_id.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/discussion/discussion_prompt_builder.h"
#include "src/parent/discussion/discussion_turn_parser.h"
#include "src/parent/discussion/discussion_wire.pb.h"
#include "src/process/process_exit_status.h"
#include "src/process/process_wait_status.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_CAPTURED_STREAM_BYTES = std::size_t{4U} * 1024U * 1024U;
constexpr std::size_t MAX_TAIL_RING_BYTES = std::size_t{2U} * 1024U * 1024U;
constexpr std::size_t MAX_DRAIN_BYTES_PER_PUMP = std::size_t{64U} * 1024U;

struct BoundedFileReadResult {
  std::optional<std::string> contents = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

BoundedFileReadResult read_bounded_file_if_present(std::filesystem::path const& path) {
  std::error_code error;
  if (!std::filesystem::exists(path, error) || error != std::error_code{}) {
    return {};
  }
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return {};
  }
  std::string contents;
  std::array<char, 4096> chunk{};
  while (input.good()) {
    input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    std::streamsize const count = input.gcount();
    if (count > 0) {
      auto const chunk_size = static_cast<std::size_t>(count);
      if (contents.size() + chunk_size > MAX_CAPTURED_STREAM_BYTES) {
        return {.error = "provider output file exceeded 4 MiB capture limit"};
      }
      contents.append(chunk.data(), chunk_size);
    }
  }
  if (input.bad()) {
    return {.error = "failed to read provider output file"};
  }
  return {.contents = std::move(contents), .error = std::nullopt};
}

bool is_literal_sandbox_path(std::string_view const path) {
  return !path.empty() && path.find_first_of("*?[]()\n\r") == std::string_view::npos;
}

void write_all_async_signal_safe(int const fd, char const* data, std::size_t length) noexcept {
  while (length > 0U) {
    ssize_t const written = ::write(fd, data, length);
    if (written > 0) {
      data += static_cast<std::size_t>(written);
      length -= static_cast<std::size_t>(written);
    } else if (written < 0 && errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
}

struct AgyReadOnlyCommandPolicy {
  bool enable_sandbox = false;
  std::string settings_json;
};

AgyReadOnlyCommandPolicy build_agy_readonly_command_policy(
    std::filesystem::path const& workspace_path,
    std::optional<std::filesystem::path> const& allow_prompt_file) {
  discussion_wire::AgySessionSettingsWire settings;
  discussion_wire::AgyPermissionsConfigWire* const permissions = settings.mutable_permissions();

  std::string const raw_workspace = workspace_path.string();
  std::error_code canonical_error;
  std::filesystem::path const canonical_path =
      std::filesystem::weakly_canonical(workspace_path, canonical_error);
  std::string const canonical_workspace =
      canonical_error == std::error_code{} ? canonical_path.string() : std::string{};
  bool const can_sandbox_workspace_readonly =
      is_literal_sandbox_path(raw_workspace) &&
      (canonical_workspace.empty() || is_literal_sandbox_path(canonical_workspace));

  bool enable_sandbox = false;
  if (can_sandbox_workspace_readonly) {
    // Enable agy's kernel terminal sandbox with workspace write_file(<path>) denied so read-only
    // exploration commands (ls, rg, find, git status/log/diff) work natively while the kernel
    // mounts the workspace read-only (EROFS) and blocks network/write_file/edit_file/MCP calls.
    enable_sandbox = true;
    settings.set_tool_permission("proceed-in-sandbox");
    permissions->add_deny("write_file(*)");
    permissions->add_deny("write_file(" + raw_workspace + ")");
    if (!canonical_workspace.empty() && canonical_workspace != raw_workspace) {
      permissions->add_deny("write_file(" + canonical_workspace + ")");
    }
  } else {
    // Fallback for unusual workspace paths containing glob/delimiter characters that agy's
    // literal sandbox deny parser rejects: deny all shell commands outright.
    settings.set_tool_permission("request-review");
    permissions->add_deny("write_file(*)");
    permissions->add_deny("command(*)");
  }
  permissions->add_deny("read_url(*)");
  permissions->add_deny("execute_url(*)");
  permissions->add_deny("download_url(*)");
  permissions->add_deny("mcp(*)");
  if (allow_prompt_file.has_value() && !allow_prompt_file->empty()) {
    permissions->add_allow("read_file(" + allow_prompt_file->string() + ")");
  }
  std::string serialized;
  google::protobuf::json::PrintOptions options;
  options.always_print_fields_with_no_presence = false;
  absl::Status const status =
      google::protobuf::json::MessageToJsonString(settings, &serialized, options);
  if (!status.ok()) {
    throw std::runtime_error("failed to serialize agy read-only settings JSON: " +
                             std::string(status.message()));
  }
  return AgyReadOnlyCommandPolicy{
      .enable_sandbox = enable_sandbox,
      .settings_json = std::move(serialized),
  };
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

SingleAttemptResult run_single_provider_attempt(
    AgentProvider const provider, DiscussionLocation const& location, std::string_view const prompt,
    DiscussionProviderCommandConfig const& config, std::chrono::milliseconds const timeout_budget,
    std::atomic<bool> const* const cancel_flag,
    std::function<void(DiscussionLiveProgressUpdate const&)> const& on_progress) {
  DiscussionProviderCommandConfig attempt_config = config;
  attempt_config.turn_timeout = timeout_budget;
  BuiltProviderTurnCommand built =
      build_provider_turn_command(provider, location, prompt, attempt_config);
  struct CleanupGuard {
    BuiltProviderTurnCommand const& ref;
    ~CleanupGuard() { cleanup_built_turn_command_files(ref); }
  } const cleanup_guard{built};

  DiscussionSubprocess process =
      DiscussionSubprocess::start(built.argv, location.workspace_path, built.stdin_payload);
  if (on_progress != nullptr) {
    std::string last_emitted_summary;
    process.set_on_stdout_line([provider, &on_progress, last = std::move(last_emitted_summary)](
                                   std::string_view const line) mutable {
      std::optional<DiscussionLiveProgressUpdate> const parsed =
          parse_provider_progress_line(provider, line);
      if (!parsed.has_value() || parsed->summary.empty()) {
        return;
      }
      if (!parsed->counts_as_step && parsed->summary == last) {
        return;
      }
      last = parsed->summary;
      on_progress(*parsed);
    });
  }
  SubprocessRunOutcome const outcome =
      process.wait_for_completion(timeout_budget, cancel_flag, config.cancel_grace_period);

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
        .attempt_id = 0U,
        .message = std::string(agent_provider_display_name(provider)) + " turn timed out",
        .stderr_diagnostics = outcome.stderr_bytes,
        .blocking_tool_denial = false,
    };
    return attempt;
  }

  std::optional<std::string> last_message_contents;
  if (built.last_message_output_path.has_value()) {
    BoundedFileReadResult read_result =
        read_bounded_file_if_present(*built.last_message_output_path);
    if (read_result.error.has_value()) {
      attempt.failure = DiscussionTurnFailureInput{
          .attempt_id = 0U,
          .message = std::move(*read_result.error),
          .stderr_diagnostics = outcome.stderr_bytes,
          .blocking_tool_denial = false,
      };
      return attempt;
    }
    last_message_contents = std::move(read_result.contents);
  }
  std::optional<std::string_view> const last_message_view =
      last_message_contents.has_value() ? std::optional<std::string_view>(*last_message_contents)
                                        : std::nullopt;

  ProviderResponseExtraction extraction = extract_provider_response(ProviderResponseInput{
      .provider = provider,
      .stdout_bytes = outcome.stdout_bytes,
      .stderr_bytes = outcome.stderr_bytes,
      .last_message_file_bytes = last_message_view,
      .stdout_tail_lines = outcome.stdout_tail_lines.empty()
                               ? std::nullopt
                               : std::optional<std::string_view>(outcome.stdout_tail_lines),
      .stdout_truncated = outcome.stdout_truncated,
      .stdout_oversized_line = outcome.stdout_oversized_line,
      .stdout_tail_lines_after_oversized = outcome.stdout_tail_lines_after_oversized,
  });
  attempt.stderr_diagnostics = extraction.stderr_diagnostics;
  attempt.tool_denial_detected = extraction.tool_denial_detected;

  bool const exited_ok = outcome.exit_status.has_value() && outcome.exit_status->succeeded();
  if (!exited_ok) {
    std::string detail = std::string(agent_provider_display_name(provider)) + " exited abnormally";
    if (outcome.exit_status.has_value()) {
      detail += " (exit status " + std::to_string(outcome.exit_status->value()) + ")";
    }
    bool const no_stdout_payload =
        outcome.stdout_bytes.empty() &&
        (!last_message_contents.has_value() || last_message_contents->empty());
    bool const prefer_stderr = !extraction.stderr_diagnostics.empty() &&
                               (no_stdout_payload || !extraction.provider_error.has_value());
    if (prefer_stderr) {
      detail += ": " + extraction.stderr_diagnostics;
    } else if (extraction.provider_error.has_value()) {
      detail += ": " + *extraction.provider_error;
    }
    attempt.failure = DiscussionTurnFailureInput{
        .attempt_id = 0U,
        .message = std::move(detail),
        .stderr_diagnostics = extraction.stderr_diagnostics,
        .blocking_tool_denial = extraction.tool_denial_detected,
    };
    return attempt;
  }

  if (extraction.provider_error.has_value() || !extraction.response_text.has_value()) {
    attempt.failure = DiscussionTurnFailureInput{
        .attempt_id = 0U,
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
  if (location.workspace_path.empty() || !location.workspace_path.is_absolute()) {
    throw std::invalid_argument("discussion workspace path must be an absolute path");
  }
  if (config.scratch_directory.has_value() &&
      (config.scratch_directory->empty() || !config.scratch_directory->is_absolute())) {
    throw std::invalid_argument("discussion scratch directory must be an absolute path");
  }
  std::vector<std::string> base_command = agent_launch_command(provider, config.commands);
  std::filesystem::path const scratch_dir =
      config.scratch_directory.has_value() ? *config.scratch_directory
                                           : base::default_user_private_directory("moe-discussion");
  if (!scratch_dir.is_absolute()) {
    throw std::invalid_argument("discussion scratch directory must be an absolute path");
  }
  if (base::is_path_within_directory(scratch_dir, location.workspace_path) ||
      (scratch_dir.has_parent_path() &&
       base::is_path_within_directory(scratch_dir.parent_path(), location.workspace_path))) {
    throw std::invalid_argument("discussion scratch directory must be outside workspace path");
  }

  BuiltProviderTurnCommand built;
  built.argv = std::move(base_command);

  switch (provider) {
    case AgentProvider::CODEX: {
      std::filesystem::path const last_msg_path =
          base::create_private_temp_file(scratch_dir, "codex-last-", "");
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
      std::optional<std::filesystem::path> oversized_prompt_file;
      bool const has_nul = prompt.find('\0') != std::string_view::npos;
      if (prompt.size() > MAX_EXECVE_AGENT_PROMPT_BYTES || has_nul) {
        oversized_prompt_file = base::create_private_temp_file(scratch_dir, "agy-prompt-", prompt);
        built.cleanup_files.push_back(*oversized_prompt_file);
      }

      AgyReadOnlyCommandPolicy const policy =
          build_agy_readonly_command_policy(location.workspace_path, oversized_prompt_file);
      built.argv.emplace_back("--disable-slash-commands");
      if (policy.enable_sandbox) {
        built.argv.emplace_back("--sandbox");
      }
      built.argv.emplace_back("--output-format");
      built.argv.emplace_back("stream-json");
      built.argv.emplace_back("--print-timeout");
      built.argv.push_back(format_timeout_seconds_arg(config.turn_timeout));
      built.argv.emplace_back("--settings");
      built.argv.push_back(policy.settings_json);
      built.argv.emplace_back("-p");
      if (oversized_prompt_file.has_value()) {
        built.argv.push_back("Read and follow the full discussion prompt stored in: " +
                             oversized_prompt_file->string());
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
      stdout_truncated(std::exchange(other.stdout_truncated, false)),
      stdout_oversized_line(std::exchange(other.stdout_oversized_line, false)),
      stdout_lines_after_last_oversized(std::exchange(other.stdout_lines_after_last_oversized, 0U)),
      pending_stdout_line(std::move(other.pending_stdout_line)),
      pending_stdout_line_oversized(std::exchange(other.pending_stdout_line_oversized, false)),
      stdout_tail_ring(std::move(other.stdout_tail_ring)),
      stdout_tail_ring_bytes(std::exchange(other.stdout_tail_ring_bytes, 0U)),
      stderr_buffer(std::move(other.stderr_buffer)),
      reaped_status(std::exchange(other.reaped_status, std::nullopt)),
      on_stdout_line(std::move(other.on_stdout_line)),
      group_confirmed_empty(std::exchange(other.group_confirmed_empty, false)),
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
  stdout_truncated = std::exchange(other.stdout_truncated, false);
  stdout_oversized_line = std::exchange(other.stdout_oversized_line, false);
  stdout_lines_after_last_oversized = std::exchange(other.stdout_lines_after_last_oversized, 0U);
  pending_stdout_line = std::move(other.pending_stdout_line);
  pending_stdout_line_oversized = std::exchange(other.pending_stdout_line_oversized, false);
  stdout_tail_ring = std::move(other.stdout_tail_ring);
  stdout_tail_ring_bytes = std::exchange(other.stdout_tail_ring_bytes, 0U);
  stderr_buffer = std::move(other.stderr_buffer);
  reaped_status = std::exchange(other.reaped_status, std::nullopt);
  on_stdout_line = std::move(other.on_stdout_line);
  group_confirmed_empty = std::exchange(other.group_confirmed_empty, false);
  canceled = std::exchange(other.canceled, false);
  return *this;
}

bool DiscussionSubprocess::is_process_group_alive() noexcept {
  if (!process_group_pid.is_valid_parent_process() || group_confirmed_empty) {
    return false;
  }
  if (::kill(-process_group_pid.value(), 0) != 0 && errno == ESRCH) {
    group_confirmed_empty = true;
    return false;
  }
  return true;
}

void DiscussionSubprocess::cleanup_owned_process() noexcept {
  if (!reaped_status.has_value() || is_process_group_alive()) {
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
  group_confirmed_empty = true;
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

  // Prepare exec argv and working-directory pointers BEFORE fork() so the child performs zero
  // heap allocations between fork() and execvp().
  std::vector<char*> exec_argv = build_exec_argv(argv);
  std::size_t const exec_argv0_len = argv.front().size();
  std::string const cwd_storage = working_directory.string();
  char const* const cwd_cstr = cwd_storage.empty() ? nullptr : cwd_storage.c_str();
  std::size_t const cwd_len = cwd_storage.size();
  int const child_stdin_fd = child_stdin_read.get().value();
  int const child_stdout_fd = child_stdout_write.get().value();
  int const child_stderr_fd = child_stderr_write.get().value();
  int const parent_stdin_fd = parent_stdin_write.get().value();
  int const parent_stdout_fd = parent_stdout_read.get().value();
  int const parent_stderr_fd = parent_stderr_read.get().value();

  base::ProcessId const pid(::fork());
  if (pid.is_error()) {
    throw std::system_error(errno, std::generic_category(), "fork discussion subprocess");
  }
  if (pid.is_child_process()) {
    static_cast<void>(::setpgid(0, 0));
    static_cast<void>(::close(parent_stdin_fd));
    static_cast<void>(::close(parent_stdout_fd));
    static_cast<void>(::close(parent_stderr_fd));

    if (::dup2(child_stdin_fd, STDIN_FILENO) < 0 || ::dup2(child_stdout_fd, STDOUT_FILENO) < 0 ||
        ::dup2(child_stderr_fd, STDERR_FILENO) < 0) {
      ::_exit(126);
    }
    static_cast<void>(::close(child_stdin_fd));
    static_cast<void>(::close(child_stdout_fd));
    static_cast<void>(::close(child_stderr_fd));

    if (cwd_cstr != nullptr && ::chdir(cwd_cstr) != 0) {
      static constexpr std::string_view CHDIR_PREFIX = "failed to chdir to '";
      static constexpr std::string_view CHDIR_SUFFIX = "'\n";
      write_all_async_signal_safe(STDERR_FILENO, CHDIR_PREFIX.data(), CHDIR_PREFIX.size());
      write_all_async_signal_safe(STDERR_FILENO, cwd_cstr, cwd_len);
      write_all_async_signal_safe(STDERR_FILENO, CHDIR_SUFFIX.data(), CHDIR_SUFFIX.size());
      ::_exit(126);
    }
    ::execvp(exec_argv[0], exec_argv.data());
    int const exec_errno = errno;
    static constexpr std::string_view EXEC_PREFIX = "failed to execute '";
    static constexpr std::string_view NOT_FOUND_SUFFIX = "': command not found in PATH\n";
    static constexpr std::string_view PERM_DENIED_SUFFIX = "': permission denied\n";
    static constexpr std::string_view EXEC_FAILED_SUFFIX = "': execvp failed\n";
    write_all_async_signal_safe(STDERR_FILENO, EXEC_PREFIX.data(), EXEC_PREFIX.size());
    write_all_async_signal_safe(STDERR_FILENO, exec_argv[0], exec_argv0_len);
    if (exec_errno == ENOENT) {
      write_all_async_signal_safe(STDERR_FILENO, NOT_FOUND_SUFFIX.data(), NOT_FOUND_SUFFIX.size());
    } else if (exec_errno == EACCES) {
      write_all_async_signal_safe(STDERR_FILENO, PERM_DENIED_SUFFIX.data(),
                                  PERM_DENIED_SUFFIX.size());
    } else {
      write_all_async_signal_safe(STDERR_FILENO, EXEC_FAILED_SUFFIX.data(),
                                  EXEC_FAILED_SUFFIX.size());
    }
    ::_exit(exec_errno == ENOENT ? 127 : 126);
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

void DiscussionSubprocess::flush_pending_stdout_tail_line() {
  if (pending_stdout_line_oversized) {
    stdout_oversized_line = true;
    stdout_lines_after_last_oversized = 0U;
    pending_stdout_line.clear();
    pending_stdout_line_oversized = false;
    return;
  }
  if (pending_stdout_line.empty()) {
    return;
  }
  if (on_stdout_line != nullptr) {
    on_stdout_line(pending_stdout_line);
  }
  if (pending_stdout_line.size() > MAX_TAIL_RING_BYTES) {
    stdout_oversized_line = true;
    stdout_lines_after_last_oversized = 0U;
    pending_stdout_line.clear();
    return;
  }
  stdout_tail_ring_bytes += pending_stdout_line.size() + 1U;
  stdout_tail_ring.push_back(std::move(pending_stdout_line));
  pending_stdout_line.clear();
  if (stdout_oversized_line) {
    ++stdout_lines_after_last_oversized;
  }
  while (stdout_tail_ring_bytes > MAX_TAIL_RING_BYTES && stdout_tail_ring.size() > 1U) {
    stdout_tail_ring_bytes -= stdout_tail_ring.front().size() + 1U;
    stdout_tail_ring.pop_front();
  }
}

void DiscussionSubprocess::append_stdout_chunk(std::string_view chunk) {
  std::size_t const available = stdout_buffer.size() < MAX_CAPTURED_STREAM_BYTES
                                    ? MAX_CAPTURED_STREAM_BYTES - stdout_buffer.size()
                                    : 0U;
  if (available > 0U) {
    std::size_t const head_len = std::min(available, chunk.size());
    stdout_buffer.append(chunk.substr(0U, head_len));
    if (head_len < chunk.size()) {
      stdout_truncated = true;
    }
  } else if (!chunk.empty()) {
    stdout_truncated = true;
  }

  // Always track complete trailing lines in a bounded ring so large JSONL streams never drop
  // terminal result/failure events when stdout_buffer fills up.
  while (!chunk.empty()) {
    std::size_t const nl = chunk.find('\n');
    std::string_view const segment = nl == std::string_view::npos ? chunk : chunk.substr(0U, nl);
    if (!pending_stdout_line_oversized) {
      if (pending_stdout_line.size() + segment.size() > MAX_TAIL_RING_BYTES) {
        pending_stdout_line.clear();
        pending_stdout_line_oversized = true;
        stdout_oversized_line = true;
        stdout_lines_after_last_oversized = 0U;
      } else {
        pending_stdout_line.append(segment);
      }
    }
    if (nl == std::string_view::npos) {
      break;
    }
    flush_pending_stdout_tail_line();
    chunk.remove_prefix(nl + 1U);
  }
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
      stdin_fd.reset();
      break;
    }
    if (stdin_fd.valid() && stdin_offset >= stdin_buffer.size()) {
      stdin_fd.reset();
    }
  }

  if (stdout_fd.valid()) {
    std::array<char, 4096> chunk{};
    std::size_t bytes_drained = 0U;
    while (bytes_drained < MAX_DRAIN_BYTES_PER_PUMP) {
      ssize_t const count = ::read(stdout_fd.get().value(), chunk.data(), chunk.size());
      if (count > 0) {
        auto const read_size = static_cast<std::size_t>(count);
        bytes_drained += read_size;
        append_stdout_chunk(std::string_view(chunk.data(), read_size));
        continue;
      }
      if (count == 0) {
        flush_pending_stdout_tail_line();
        stdout_fd.reset();
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      flush_pending_stdout_tail_line();
      stdout_fd.reset();
      break;
    }
  }

  if (stderr_fd.valid()) {
    std::array<char, 4096> chunk{};
    std::size_t bytes_drained = 0U;
    while (bytes_drained < MAX_DRAIN_BYTES_PER_PUMP) {
      ssize_t const count = ::read(stderr_fd.get().value(), chunk.data(), chunk.size());
      if (count > 0) {
        auto const read_size = static_cast<std::size_t>(count);
        bytes_drained += read_size;
        std::size_t const available = stderr_buffer.size() < MAX_CAPTURED_STREAM_BYTES
                                          ? MAX_CAPTURED_STREAM_BYTES - stderr_buffer.size()
                                          : 0U;
        if (available > 0U) {
          stderr_buffer.append(chunk.data(), std::min(available, read_size));
        }
        continue;
      }
      if (count == 0) {
        stderr_fd.reset();
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      stderr_fd.reset();
      break;
    }
  }
}

bool DiscussionSubprocess::try_reap() {
  if (reaped_status.has_value()) {
    return true;
  }
  if (!child_pid.is_valid_parent_process()) {
    return true;
  }
  int raw_status = 0;
  pid_t const result = ::waitpid(child_pid.value(), &raw_status, WNOHANG);
  if (result == child_pid.value()) {
    reaped_status =
        process::ProcessExitStatus::from_wait_status(process::ProcessWaitStatus(raw_status));
    child_pid = base::ProcessId{};
    return true;
  }
  if (result < 0 && errno == ECHILD) {
    reaped_status = process::ProcessExitStatus::exited(1);
    child_pid = base::ProcessId{};
    return true;
  }
  return false;
}

void DiscussionSubprocess::terminate_process_group(int const signal_number) noexcept {
  if (!process_group_pid.is_valid_parent_process() || group_confirmed_empty) {
    return;
  }
  if (::kill(-process_group_pid.value(), signal_number) != 0 && errno == ESRCH) {
    group_confirmed_empty = true;
  }
}

void DiscussionSubprocess::reap_blocking() noexcept {
  if (!child_pid.is_valid_parent_process() || reaped_status.has_value()) {
    return;
  }
  int raw_status = 0;
  while (true) {
    pid_t const result = ::waitpid(child_pid.value(), &raw_status, 0);
    if (result == child_pid.value()) {
      reaped_status =
          process::ProcessExitStatus::from_wait_status(process::ProcessWaitStatus(raw_status));
      child_pid = base::ProcessId{};
      return;
    }
    if (result < 0 && errno == EINTR) {
      continue;
    }
    reaped_status = process::ProcessExitStatus::exited(1);
    child_pid = base::ProcessId{};
    return;
  }
}

void DiscussionSubprocess::request_cancel(std::chrono::milliseconds const grace_period) {
  canceled = true;
  stdin_fd.reset();
  bool const group_active = !reaped_status.has_value() || stdout_fd.valid() || stderr_fd.valid() ||
                            is_process_group_alive();
  if (!group_active) {
    return;
  }
  terminate_process_group(SIGTERM);
  auto const deadline = std::chrono::steady_clock::now() + grace_period;
  while (std::chrono::steady_clock::now() < deadline) {
    pump_io();
    if (try_reap() && !stdout_fd.valid() && !stderr_fd.valid() && !is_process_group_alive()) {
      return;
    }
    ::poll(nullptr, 0, 10);
  }
  terminate_process_group(SIGKILL);
  if (!reaped_status.has_value()) {
    reap_blocking();
  }
  // Give the kernel a brief tick to finish tearing down SIGKILLed descendants so callers can
  // immediately observe process-group termination.
  for (int attempt = 0; attempt < 10 && is_process_group_alive(); ++attempt) {
    ::poll(nullptr, 0, 5);
  }
  pump_io();
  flush_pending_stdout_tail_line();
  stdout_fd.reset();
  stderr_fd.reset();
}

SubprocessRunOutcome DiscussionSubprocess::wait_for_completion(
    std::chrono::milliseconds const timeout, std::atomic<bool> const* const cancel_flag,
    std::chrono::milliseconds const cancel_grace_period) {
  auto const deadline = std::chrono::steady_clock::now() + timeout;
  bool timed_out = false;

  while (true) {
    pump_io();
    bool const reaped = try_reap();
    if (reaped && !stdout_fd.valid() && !stderr_fd.valid()) {
      break;
    }

    if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_relaxed)) {
      request_cancel(cancel_grace_period);
      break;
    }

    auto const now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      timed_out = true;
      request_cancel(cancel_grace_period);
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

  flush_pending_stdout_tail_line();
  std::string tail_lines;
  if (stdout_truncated || stdout_oversized_line) {
    tail_lines.reserve(stdout_tail_ring_bytes);
    for (std::string const& line : stdout_tail_ring) {
      tail_lines.append(line);
      tail_lines.push_back('\n');
    }
  }
  std::size_t const tail_lines_after_oversized =
      stdout_oversized_line ? std::min(stdout_lines_after_last_oversized, stdout_tail_ring.size())
                            : 0U;

  return SubprocessRunOutcome{
      .exit_status = reaped_status,
      .stdout_bytes = std::move(stdout_buffer),
      .stdout_tail_lines = std::move(tail_lines),
      .stderr_bytes = std::move(stderr_buffer),
      .stdout_truncated = stdout_truncated,
      .stdout_oversized_line = stdout_oversized_line,
      .stdout_tail_lines_after_oversized = tail_lines_after_oversized,
      .timed_out = timed_out,
      .canceled = canceled,
  };
}

DiscussionTurnExecutionResult execute_discussion_turn(
    AgentProvider const provider, DiscussionLocation const& location, std::string_view const prompt,
    std::uint32_t const turn_number, DiscussionProviderCommandConfig const& config,
    std::atomic<bool> const* const cancel_flag, DiscussionTurnExecutionContext const& context) {
  auto const overall_deadline = std::chrono::steady_clock::now() + config.turn_timeout;
  auto remaining_budget = [&]() -> std::chrono::milliseconds {
    auto const now = std::chrono::steady_clock::now();
    if (now >= overall_deadline) {
      return std::chrono::milliseconds(0);
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(overall_deadline - now);
  };

  std::chrono::milliseconds const first_budget =
      std::max(std::chrono::milliseconds(1), remaining_budget());
  SingleAttemptResult first = run_single_provider_attempt(
      provider, location, prompt, config, first_budget, cancel_flag, context.on_progress);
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

  // Independent CONTRIBUTOR turns emit plain prose without a JSON trailer and skip repair retries,
  // while retaining subprocess, provider-error, tool-denial, and non-empty response checks.
  if (context.role == DiscussionTurnRole::CONTRIBUTOR) {
    std::string trimmed = base::trim_ascii_whitespace(*first.response_text);
    if (trimmed.empty()) {
      return DiscussionTurnExecutionResult{
          .failure =
              DiscussionTurnFailureInput{
                  .attempt_id = 0U,
                  .message = std::string(agent_provider_display_name(provider)) +
                             " contributor returned an empty response",
                  .stderr_diagnostics = first.stderr_diagnostics,
                  .blocking_tool_denial = first.tool_denial_detected,
              },
          .stderr_diagnostics = std::move(first.stderr_diagnostics),
          .tool_denial_detected = first.tool_denial_detected,
      };
    }
    ParsedDiscussionTurnPayload payload;
    payload.verdict = DiscussionTurnVerdict::PROPOSAL;
    payload.prose = std::move(trimmed);
    return DiscussionTurnExecutionResult{
        .payload = std::move(payload),
        .stderr_diagnostics = std::move(first.stderr_diagnostics),
        .tool_denial_detected = first.tool_denial_detected,
    };
  }

  auto parse_and_validate =
      [&](std::string_view const response_text) -> ParsedDiscussionTurnResult {
    ParsedDiscussionTurnResult result =
        parse_discussion_turn_trailer(provider, response_text, turn_number);
    if (result.payload.has_value() && context.semantic_validator) {
      if (std::optional<std::string> semantic_error = context.semantic_validator(*result.payload);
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

  // Enforce one shared deadline per logical turn across initial attempt and repair retry.
  std::chrono::milliseconds const repair_budget = remaining_budget();
  if (repair_budget <= std::chrono::milliseconds(0)) {
    return DiscussionTurnExecutionResult{
        .failure =
            DiscussionTurnFailureInput{
                .attempt_id = 0U,
                .message = std::string(agent_provider_display_name(provider)) +
                           " turn timed out before repair retry",
                .stderr_diagnostics = first.stderr_diagnostics,
                .blocking_tool_denial = first.tool_denial_detected,
            },
        .stderr_diagnostics = std::move(first.stderr_diagnostics),
        .tool_denial_detected = first.tool_denial_detected,
        .timed_out = true,
    };
  }

  // Single automatic format/contract-repair retry with full role, point, and schema context.
  if (context.on_progress != nullptr) {
    context.on_progress(DiscussionLiveProgressUpdate{
        .summary = "Repairing JSON trailer format...",
        .counts_as_step = true,
    });
  }
  std::string const repair_prompt = build_discussion_repair_prompt(DiscussionRepairPromptInput{
      .previous_response = *first.response_text,
      .parse_error = parsed.error.value_or("invalid structured trailer"),
      .role = context.role,
      .turn_number = turn_number,
      .current_points = context.current_points,
  });
  SingleAttemptResult repair = run_single_provider_attempt(
      provider, location, repair_prompt, config, repair_budget, cancel_flag, context.on_progress);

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
    DiscussionTurnFailureInput failure = repair.failure.value_or(DiscussionTurnFailureInput{
        .attempt_id = 0U,
        .message = "repair retry produced no response",
        .stderr_diagnostics = {},
        .blocking_tool_denial = false,
    });
    failure.stderr_diagnostics = combined_stderr;
    failure.blocking_tool_denial = failure.blocking_tool_denial || any_tool_denial;
    return DiscussionTurnExecutionResult{
        .failure = std::move(failure),
        .stderr_diagnostics = std::move(combined_stderr),
        .tool_denial_detected = any_tool_denial,
        .used_repair_retry = true,
        .timed_out = repair.timed_out,
    };
  }

  ParsedDiscussionTurnResult reparsed = parse_and_validate(*repair.response_text);
  if (reparsed.payload.has_value()) {
    std::string original_prose = extract_prose_before_terminal_fence(*first.response_text);
    if (!original_prose.empty()) {
      reparsed.payload->prose = std::move(original_prose);
    }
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
              .attempt_id = 0U,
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
    std::vector<DiscussionDispatchPlan> const plans = next_discussion_dispatches(discussion);
    if (plans.empty()) {
      break;
    }
    DiscussionTimestamp const dispatch_time = clock();
    mark_turns_dispatched(discussion, plans, dispatch_time);
    Discussion const dispatch_snapshot = discussion;

    bool canceled = false;
    bool failed = false;
    for (DiscussionDispatchPlan const& plan : plans) {
      DiscussionTurnExecutionResult result;
      try {
        std::string const prompt = build_discussion_turn_prompt(dispatch_snapshot, plan.provider,
                                                                plan.role, plan.turn_number);
        DiscussionTurnExecutionContext context{
            .role = plan.role,
            .current_points = dispatch_snapshot.current_points,
            .semantic_validator =
                [&](ParsedDiscussionTurnPayload const& payload) {
                  return validate_turn_payload_for_dispatch(dispatch_snapshot, plan.role, payload);
                },
        };
        result = execute_discussion_turn(plan.provider, dispatch_snapshot.location, prompt,
                                         plan.turn_number, config, cancel_flag, context);
      } catch (std::exception const& err) {
        static_cast<void>(apply_discussion_turn_failure(
            discussion,
            DiscussionTurnFailureInput{
                .attempt_id = plan.attempt_id,
                .message = std::string("turn setup failed: ") + err.what(),
                .stderr_diagnostics = {},
                .blocking_tool_denial = false,
            },
            clock()));
        failed = true;
        break;
      }
      DiscussionTimestamp const finish_time = clock();

      if (result.canceled) {
        cancel_active_discussion_turn(discussion, finish_time);
        canceled = true;
        break;
      }
      if (result.failure.has_value() || !result.payload.has_value()) {
        DiscussionTurnFailureInput failure = result.failure.value_or(DiscussionTurnFailureInput{
            .attempt_id = plan.attempt_id,
            .message = "turn produced no payload",
            .stderr_diagnostics = result.stderr_diagnostics,
            .blocking_tool_denial = result.tool_denial_detected,
        });
        failure.attempt_id = plan.attempt_id;
        static_cast<void>(apply_discussion_turn_failure(discussion, failure, finish_time));
        failed = true;
        break;
      }

      static_cast<void>(
          apply_discussion_turn(discussion,
                                DiscussionTurnCommitInput{
                                    .attempt_id = plan.attempt_id,
                                    .provider = plan.provider,
                                    .role = plan.role,
                                    .payload = std::move(*result.payload),
                                    .stderr_diagnostics = std::move(result.stderr_diagnostics),
                                    .tool_denial_detected = result.tool_denial_detected,
                                    .dispatched_nudge_sequence = plan.max_nudge_sequence,
                                },
                                finish_time));
    }
    if (canceled || failed) {
      break;
    }
  }
}

}  // namespace moe::parent
