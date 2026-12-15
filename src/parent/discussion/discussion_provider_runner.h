#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/owned_file_descriptor.h"
#include "src/base/process_id.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_turn_parser.h"
#include "src/process/process_exit_status.h"

namespace moe::parent {

struct DiscussionProviderCommandConfig {
  AgentProviderCommands commands;
  std::chrono::milliseconds turn_timeout = std::chrono::seconds(360);
  std::chrono::milliseconds cancel_grace_period = std::chrono::milliseconds(200);
  std::optional<std::filesystem::path> scratch_directory = std::nullopt;
};

struct BuiltProviderTurnCommand {
  std::vector<std::string> argv;
  std::optional<std::string> stdin_payload = std::nullopt;
  std::optional<std::filesystem::path> last_message_output_path = std::nullopt;
  std::vector<std::filesystem::path> cleanup_files;
};

struct SubprocessRunOutcome {
  std::optional<process::ProcessExitStatus> exit_status = std::nullopt;
  std::string stdout_bytes;
  std::string stdout_tail_lines;
  std::string stderr_bytes;
  bool stdout_truncated = false;
  bool stdout_oversized_line = false;
  std::size_t stdout_tail_lines_after_oversized = 0U;
  bool timed_out = false;
  bool canceled = false;
};

struct DiscussionTurnExecutionContext {
  DiscussionTurnRole role = DiscussionTurnRole::PROPOSER;
  std::vector<DiscussionDecisionPoint> current_points;
  std::function<std::optional<std::string>(ParsedDiscussionTurnPayload const&)> semantic_validator =
      nullptr;
  std::function<void(DiscussionLiveProgressUpdate const&)> on_progress = nullptr;
};

struct DiscussionTurnExecutionResult {
  std::optional<ParsedDiscussionTurnPayload> payload = std::nullopt;
  std::optional<DiscussionTurnFailureInput> failure = std::nullopt;
  std::string stderr_diagnostics;
  bool tool_denial_detected = false;
  bool used_repair_retry = false;
  bool timed_out = false;
  bool canceled = false;
};

[[nodiscard]] BuiltProviderTurnCommand build_provider_turn_command(
    AgentProvider provider, DiscussionLocation const& location, std::string_view prompt,
    DiscussionProviderCommandConfig const& config);

void cleanup_built_turn_command_files(BuiltProviderTurnCommand const& built) noexcept;

class DiscussionSubprocess {
 public:
  DiscussionSubprocess(DiscussionSubprocess const&) = delete;
  DiscussionSubprocess& operator=(DiscussionSubprocess const&) = delete;
  DiscussionSubprocess(DiscussionSubprocess&& other) noexcept;
  DiscussionSubprocess& operator=(DiscussionSubprocess&& other) noexcept;
  ~DiscussionSubprocess();

  [[nodiscard]] static DiscussionSubprocess start(std::vector<std::string> const& argv,
                                                  std::filesystem::path const& working_directory,
                                                  std::optional<std::string> stdin_payload);

  [[nodiscard]] base::ProcessId process_id() const noexcept { return child_pid; }
  void set_on_stdout_line(std::function<void(std::string_view)> callback) {
    on_stdout_line = std::move(callback);
  }

  void pump_io();
  [[nodiscard]] bool try_reap();
  void request_cancel(std::chrono::milliseconds grace_period = std::chrono::milliseconds(200));

  [[nodiscard]] SubprocessRunOutcome wait_for_completion(
      std::chrono::milliseconds timeout, std::atomic<bool> const* cancel_flag = nullptr,
      std::chrono::milliseconds cancel_grace_period = std::chrono::milliseconds(200));

 private:
  DiscussionSubprocess(base::ProcessId child_pid_value, base::OwnedFileDescriptor stdin_fd_value,
                       base::OwnedFileDescriptor stdout_fd_value,
                       base::OwnedFileDescriptor stderr_fd_value, std::string stdin_buffer_value);

  void append_stdout_chunk(std::string_view chunk);
  void flush_pending_stdout_tail_line();
  [[nodiscard]] bool is_process_group_alive() noexcept;
  void terminate_process_group(int signal_number) noexcept;
  void reap_blocking() noexcept;
  void cleanup_owned_process() noexcept;

  base::ProcessId child_pid;
  base::ProcessId process_group_pid;
  base::OwnedFileDescriptor stdin_fd;
  base::OwnedFileDescriptor stdout_fd;
  base::OwnedFileDescriptor stderr_fd;
  std::string stdin_buffer;
  std::size_t stdin_offset = 0U;
  std::string stdout_buffer;
  bool stdout_truncated = false;
  bool stdout_oversized_line = false;
  std::size_t stdout_lines_after_last_oversized = 0U;
  std::string pending_stdout_line;
  bool pending_stdout_line_oversized = false;
  std::deque<std::string> stdout_tail_ring;
  std::size_t stdout_tail_ring_bytes = 0U;
  std::string stderr_buffer;
  std::optional<process::ProcessExitStatus> reaped_status = std::nullopt;
  std::function<void(std::string_view)> on_stdout_line;
  bool group_confirmed_empty = false;
  bool canceled = false;
};

[[nodiscard]] DiscussionTurnExecutionResult execute_discussion_turn(
    AgentProvider provider, DiscussionLocation const& location, std::string_view prompt,
    std::uint32_t turn_number, DiscussionProviderCommandConfig const& config,
    std::atomic<bool> const* cancel_flag = nullptr,
    DiscussionTurnExecutionContext const& context = {});

void run_discussion_until_idle(Discussion& discussion,
                               DiscussionProviderCommandConfig const& config,
                               std::function<DiscussionTimestamp()> const& clock,
                               std::atomic<bool> const* cancel_flag = nullptr);

}  // namespace moe::parent
