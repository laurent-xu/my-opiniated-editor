#include "src/parent/discussion/discussion_manager.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/base/process_id.h"
#include "src/parent/discussion/discussion_reducer.h"

namespace moe::parent {
namespace {

std::uint64_t next_sequence_from_discussions(std::vector<Discussion> const& discussions) {
  std::uint64_t highest = 0U;
  constexpr std::string_view PREFIX = "disc-";
  for (Discussion const& discussion : discussions) {
    std::string_view const raw = discussion.id.value();
    if (!raw.starts_with(PREFIX)) {
      continue;
    }
    std::string_view const suffix = raw.substr(PREFIX.size());
    std::uint64_t value = 0U;
    auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
    if (ec == std::errc{} && ptr == suffix.data() + suffix.size()) {
      highest = std::max(highest, value);
    }
  }
  return highest + 1U;
}

std::size_t json_char_bytes(unsigned char const byte) noexcept {
  if (byte == '"' || byte == '\\' || byte == '\n' || byte == '\r' || byte == '\t' || byte == '\b' ||
      byte == '\f') {
    return 2U;
  }
  // Protobuf JSON escapes control chars and HTML-sensitive chars ('<', '>', '&') as 6-byte \uXXXX
  // sequences; non-ASCII UTF-8 bytes can expand up to 3x if escaped.
  if (byte < 0x20U || byte == '<' || byte == '>' || byte == '&' || byte == 0x7FU) {
    return 6U;
  }
  if (byte >= 0x80U) {
    return 3U;
  }
  return 1U;
}

std::size_t estimate_json_string_bytes(std::string_view const input) noexcept {
  std::size_t total = 2U;
  for (char const ch : input) {
    total += json_char_bytes(static_cast<unsigned char>(ch));
  }
  return total;
}

std::size_t utf8_codepoint_length(std::string_view const input, std::size_t const offset) noexcept {
  if (offset >= input.size()) {
    return 0U;
  }
  auto const b0 = static_cast<unsigned char>(input[offset]);
  if (b0 < 0x80U) {
    return 1U;
  }
  if ((b0 & 0xE0U) == 0xC0U && offset + 2U <= input.size()) {
    return 2U;
  }
  if ((b0 & 0xF0U) == 0xE0U && offset + 3U <= input.size()) {
    return 3U;
  }
  if ((b0 & 0xF8U) == 0xF0U && offset + 4U <= input.size()) {
    return 4U;
  }
  return 1U;
}

std::string slice_utf8_for_json_budget(std::string_view const input, std::size_t start_offset,
                                       std::size_t const max_json_bytes, std::size_t& end_offset) {
  if (start_offset >= input.size()) {
    end_offset = input.size();
    return {};
  }
  while (start_offset < input.size() &&
         (static_cast<unsigned char>(input[start_offset]) & 0xC0U) == 0x80U) {
    ++start_offset;
  }
  std::size_t cursor = start_offset;
  std::size_t used_json_bytes = 2U;
  while (cursor < input.size()) {
    std::size_t const cp_len = utf8_codepoint_length(input, cursor);
    std::size_t cp_json = 0U;
    for (std::size_t k = 0U; k < cp_len; ++k) {
      cp_json += json_char_bytes(static_cast<unsigned char>(input[cursor + k]));
    }
    if (cursor > start_offset && used_json_bytes + cp_json > max_json_bytes) {
      break;
    }
    used_json_bytes += cp_json;
    cursor += cp_len;
  }
  end_offset = cursor;
  return std::string(input.substr(start_offset, end_offset - start_offset));
}

std::string truncate_utf8_prefix(std::string_view const input, std::size_t const max_json_bytes,
                                 bool& truncated) {
  if (estimate_json_string_bytes(input) <= max_json_bytes) {
    return std::string(input);
  }
  truncated = true;
  constexpr std::string_view SUFFIX = "\n... [truncated]";
  std::size_t const suffix_json = estimate_json_string_bytes(SUFFIX);
  if (max_json_bytes <= suffix_json) {
    return std::string(SUFFIX.substr(0U, max_json_bytes));
  }
  std::size_t end_offset = 0U;
  std::string out = slice_utf8_for_json_budget(input, 0U, max_json_bytes - suffix_json, end_offset);
  out.append(SUFFIX);
  return out;
}

std::size_t estimate_turn_json_bytes(DiscussionTurn const& turn) noexcept {
  std::size_t total = 384U + estimate_json_string_bytes(turn.prose) +
                      estimate_json_string_bytes(turn.stderr_diagnostics);
  if (turn.brief.has_value()) {
    total += estimate_json_string_bytes(*turn.brief) + 16U;
  }
  if (turn.disputed_decision.has_value()) {
    total += estimate_json_string_bytes(*turn.disputed_decision) + 24U;
  }
  if (turn.evidence.has_value()) {
    total += estimate_json_string_bytes(*turn.evidence) + 16U;
  }
  if (turn.resolution_condition.has_value()) {
    total += estimate_json_string_bytes(*turn.resolution_condition) + 28U;
  }
  if (turn.hard_block_reason.has_value()) {
    total += estimate_json_string_bytes(*turn.hard_block_reason) + 24U;
  }
  for (std::string const& ref : turn.refs) {
    total += estimate_json_string_bytes(ref) + 4U;
  }
  for (std::string const& assumption : turn.working_assumptions) {
    total += estimate_json_string_bytes(assumption) + 4U;
  }
  return total;
}

std::string sanitize_utf8_for_aux(std::string_view const input) {
  std::string out;
  out.reserve(input.size());
  std::size_t i = 0U;
  while (i < input.size()) {
    auto const b0 = static_cast<unsigned char>(input[i]);
    if (b0 < 0x80U) {
      out.push_back(static_cast<char>(b0));
      ++i;
      continue;
    }
    if ((b0 & 0xE0U) == 0xC0U && i + 1U < input.size()) {
      auto const b1 = static_cast<unsigned char>(input[i + 1U]);
      if (b0 >= 0xC2U && (b1 & 0xC0U) == 0x80U) {
        out.append(input.data() + i, 2U);
        i += 2U;
        continue;
      }
    } else if ((b0 & 0xF0U) == 0xE0U && i + 2U < input.size()) {
      auto const b1 = static_cast<unsigned char>(input[i + 1U]);
      auto const b2 = static_cast<unsigned char>(input[i + 2U]);
      bool const valid = ((b1 & 0xC0U) == 0x80U) && ((b2 & 0xC0U) == 0x80U) &&
                         (b0 != 0xE0U || b1 >= 0xA0U) && (b0 != 0xEDU || b1 < 0xA0U);
      if (valid) {
        out.append(input.data() + i, 3U);
        i += 3U;
        continue;
      }
    } else if ((b0 & 0xF8U) == 0xF0U && i + 3U < input.size()) {
      auto const b1 = static_cast<unsigned char>(input[i + 1U]);
      auto const b2 = static_cast<unsigned char>(input[i + 2U]);
      auto const b3 = static_cast<unsigned char>(input[i + 3U]);
      bool const valid = ((b1 & 0xC0U) == 0x80U) && ((b2 & 0xC0U) == 0x80U) &&
                         ((b3 & 0xC0U) == 0x80U) && (b0 != 0xF0U || b1 >= 0x90U) &&
                         (b0 != 0xF4U || b1 <= 0x8FU) && b0 <= 0xF4U;
      if (valid) {
        out.append(input.data() + i, 4U);
        i += 4U;
        continue;
      }
    }
    out.append("\xEF\xBF\xBD");
    ++i;
  }
  return out;
}

std::string format_turn_auxiliary_blob(DiscussionTurn const& turn) {
  std::string out;
  auto append_section = [&](std::string_view const heading, std::string_view const body) {
    if (body.empty()) {
      return;
    }
    if (!out.empty()) {
      out.append("\n\n");
    }
    out.push_back('[');
    out.append(heading);
    out.append("]\n");
    out.append(sanitize_utf8_for_aux(body));
  };
  if (turn.brief.has_value()) {
    append_section("Brief", *turn.brief);
  }
  if (turn.disputed_decision.has_value()) {
    append_section("Disputed Decision", *turn.disputed_decision);
  }
  if (turn.evidence.has_value()) {
    append_section("Evidence", *turn.evidence);
  }
  if (turn.resolution_condition.has_value()) {
    append_section("Resolution Condition", *turn.resolution_condition);
  }
  if (turn.hard_block_reason.has_value()) {
    append_section("Hard Block Reason", *turn.hard_block_reason);
  }
  if (!turn.refs.empty()) {
    std::string refs_block;
    for (std::string const& ref : turn.refs) {
      if (!refs_block.empty()) {
        refs_block.push_back('\n');
      }
      refs_block.append("- ");
      refs_block.append(ref);
    }
    append_section("References", refs_block);
  }
  if (!turn.working_assumptions.empty()) {
    std::string assumptions_block;
    for (std::string const& assumption : turn.working_assumptions) {
      if (!assumptions_block.empty()) {
        assumptions_block.push_back('\n');
      }
      assumptions_block.append("- ");
      assumptions_block.append(assumption);
    }
    append_section("Working Assumptions", assumptions_block);
  }
  if (!turn.stderr_diagnostics.empty()) {
    append_section("Diagnostics", turn.stderr_diagnostics);
  }
  return out;
}

void compact_turn_inline_aux(DiscussionTurn& copy, std::size_t const max_aux_total,
                             bool& stderr_truncated, bool& diagnostics_truncated) {
  std::size_t aux_remaining = max_aux_total;
  auto cap_string_field = [&aux_remaining](std::string& value, std::size_t const field_cap,
                                           bool& truncated_flag) {
    std::size_t const allowed = std::min(field_cap, aux_remaining);
    if (allowed == 0U) {
      if (!value.empty()) {
        truncated_flag = true;
        value.clear();
      }
      return;
    }
    std::size_t const before = value.size();
    value = truncate_utf8_prefix(value, allowed, truncated_flag);
    std::size_t const est = estimate_json_string_bytes(value);
    if (est > allowed) {
      std::size_t end_off = 0U;
      value = slice_utf8_for_json_budget(value, 0U, allowed, end_off);
      if (value.size() < before) {
        truncated_flag = true;
      }
    }
    std::size_t const consumed = estimate_json_string_bytes(value);
    aux_remaining = (consumed < aux_remaining) ? (aux_remaining - consumed) : 0U;
  };
  auto cap_optional_field = [&cap_string_field, &diagnostics_truncated](
                                std::optional<std::string>& opt, std::size_t const field_cap) {
    if (!opt.has_value()) {
      return;
    }
    cap_string_field(*opt, field_cap, diagnostics_truncated);
  };
  auto cap_string_list = [&aux_remaining, &diagnostics_truncated](std::vector<std::string>& items,
                                                                  std::size_t const per_item_cap) {
    std::vector<std::string> bounded;
    bounded.reserve(items.size());
    for (std::string const& entry : items) {
      if (aux_remaining <= 16U) {
        diagnostics_truncated = true;
        break;
      }
      std::size_t const allowed = std::min(per_item_cap, aux_remaining - 8U);
      std::size_t end_off = 0U;
      std::string clipped = slice_utf8_for_json_budget(entry, 0U, allowed, end_off);
      if (clipped.size() < entry.size()) {
        diagnostics_truncated = true;
      }
      std::size_t const consumed = estimate_json_string_bytes(clipped) + 4U;
      if (consumed > aux_remaining) {
        diagnostics_truncated = true;
        break;
      }
      aux_remaining -= consumed;
      bounded.push_back(std::move(clipped));
    }
    if (bounded.size() < items.size()) {
      diagnostics_truncated = true;
    }
    items = std::move(bounded);
  };

  std::size_t const field_cap = std::min<std::size_t>(
      MAX_SINGLE_TRANSCRIPT_TURN_BYTES / 8U, std::max<std::size_t>(256U, max_aux_total / 4U));
  cap_string_field(copy.stderr_diagnostics, field_cap, stderr_truncated);
  cap_optional_field(copy.brief, field_cap);
  cap_optional_field(copy.disputed_decision, field_cap);
  cap_optional_field(copy.evidence, field_cap);
  cap_optional_field(copy.resolution_condition, field_cap);
  cap_optional_field(copy.hard_block_reason, field_cap);
  cap_string_list(copy.refs, std::min<std::size_t>(field_cap, 512U));
  cap_string_list(copy.working_assumptions, std::min<std::size_t>(field_cap, 512U));
}

bool turn_aux_was_compacted_on_first_page(DiscussionTurn const& original,
                                          std::size_t const clamped_bytes,
                                          std::size_t const envelope_overhead_bytes) {
  DiscussionTurn probe = original;
  probe.prose.clear();
  bool stderr_trunc = false;
  bool diag_trunc = false;
  std::size_t const available_page_bytes =
      clamped_bytes > envelope_overhead_bytes ? (clamped_bytes - envelope_overhead_bytes) : 512U;
  std::size_t const max_aux_total = std::min<std::size_t>(
      available_page_bytes / 3U, std::max<std::size_t>(256U, available_page_bytes / 3U));
  compact_turn_inline_aux(probe, max_aux_total, stderr_trunc, diag_trunc);
  if (stderr_trunc || diag_trunc) {
    return true;
  }
  std::size_t const non_prose_bytes = estimate_turn_json_bytes(probe);
  if (envelope_overhead_bytes + non_prose_bytes + 256U > clamped_bytes) {
    return !original.stderr_diagnostics.empty() || original.brief.has_value() ||
           original.disputed_decision.has_value() || original.evidence.has_value() ||
           original.resolution_condition.has_value() || original.hard_block_reason.has_value() ||
           !original.refs.empty() || !original.working_assumptions.empty();
  }
  return false;
}

bool is_valid_git_head_file(std::filesystem::path const& head_path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(head_path, ec) || ec) {
    return false;
  }
  std::ifstream input(head_path);
  if (!input.is_open()) {
    return false;
  }
  std::string line;
  if (!std::getline(input, line)) {
    return false;
  }
  std::string const trimmed = base::trim_ascii_whitespace(std::move(line));
  if (trimmed.starts_with("ref: ") && trimmed.size() > 5U) {
    return true;
  }
  if (trimmed.size() != 40U && trimmed.size() != 64U) {
    return false;
  }
  return std::ranges::all_of(trimmed,
                             [](unsigned char const ch) { return std::isxdigit(ch) != 0; });
}

bool has_git_object_store(std::filesystem::path const& common_dir) {
  std::error_code ec;
  return std::filesystem::is_directory(common_dir / "objects", ec) && !ec &&
         std::filesystem::is_directory(common_dir / "refs", ec) && !ec;
}

bool is_valid_git_metadata_dir(std::filesystem::path const& git_dir) {
  std::error_code ec;
  if (!std::filesystem::is_directory(git_dir, ec) || ec) {
    return false;
  }
  if (!is_valid_git_head_file(git_dir / "HEAD")) {
    return false;
  }
  if (has_git_object_store(git_dir)) {
    return true;
  }
  std::filesystem::path const commondir_file = git_dir / "commondir";
  if (!std::filesystem::is_regular_file(commondir_file, ec) || ec) {
    return false;
  }
  std::ifstream input(commondir_file);
  std::string line;
  if (!input.is_open() || !std::getline(input, line)) {
    return false;
  }
  std::string const trimmed = base::trim_ascii_whitespace(std::move(line));
  if (trimmed.empty()) {
    return false;
  }
  std::filesystem::path target(trimmed);
  if (target.is_relative()) {
    target = git_dir / target;
  }
  return has_git_object_store(target);
}

constexpr std::size_t MAX_GIT_PROBE_STDOUT_BYTES = static_cast<std::size_t>(64U) * 1024U;
constexpr std::size_t MAX_GIT_PROBE_STEP_BYTES = static_cast<std::size_t>(4U) * 1024U;

bool probe_git_worktree_capability(std::filesystem::path const& workspace_path,
                                   bool const structural_fallback,
                                   DiscussionShutdownCheckFn const shutdown_check,
                                   std::chrono::milliseconds const timeout) {
  if (shutdown_check != nullptr && shutdown_check()) {
    return false;
  }
  AsyncGitWorktreeProbe probe =
      AsyncGitWorktreeProbe::start(workspace_path, structural_fallback, timeout);
  while (true) {
    bool const shutting_down = shutdown_check != nullptr && shutdown_check();
    if (std::optional<bool> const result =
            probe.poll_step(std::chrono::steady_clock::now(), shutting_down);
        result.has_value()) {
      return *result;
    }
    if (std::optional<base::FileDescriptor> const fd = probe.poll_descriptor(); fd.has_value()) {
      pollfd pfd{.fd = fd->value(), .events = POLLIN, .revents = 0};
      int const polled = ::poll(&pfd, 1U, 15);
      if (polled < 0 && errno != EINTR) {
        probe.cancel();
        return false;
      }
    } else {
      ::poll(nullptr, 0, 5);
    }
  }
}

bool is_valid_git_entry(std::filesystem::path const& repo_dir) {
  std::filesystem::path const git_entry = repo_dir / ".git";
  std::error_code ec;
  if (!std::filesystem::exists(git_entry, ec) || ec) {
    return false;
  }
  if (std::filesystem::is_directory(git_entry, ec) && !ec) {
    return is_valid_git_metadata_dir(git_entry);
  }
  if (!std::filesystem::is_regular_file(git_entry, ec) || ec) {
    return false;
  }
  std::ifstream input(git_entry);
  if (!input.is_open()) {
    return false;
  }
  std::string line;
  if (!std::getline(input, line)) {
    return false;
  }
  std::string const trimmed = base::trim_ascii_whitespace(std::move(line));
  constexpr std::string_view GITDIR_PREFIX = "gitdir:";
  if (!trimmed.starts_with(GITDIR_PREFIX)) {
    return false;
  }
  std::string const raw_target = base::trim_ascii_whitespace(trimmed.substr(GITDIR_PREFIX.size()));
  if (raw_target.empty()) {
    return false;
  }
  std::filesystem::path target(raw_target);
  if (target.is_relative()) {
    target = repo_dir / target;
  }
  return is_valid_git_metadata_dir(target);
}

}  // namespace

DiscussionTimestamp current_discussion_timestamp() {
  auto const now = std::chrono::system_clock::now();
  return DiscussionTimestamp(
      std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
}

DiscussionProviderCommandConfig configured_discussion_provider_config() {
  DiscussionProviderCommandConfig config;
  config.commands = configured_agent_provider_commands();
  if (char const* const raw_timeout = std::getenv("MOE_DISCUSSION_TURN_TIMEOUT_MS");
      raw_timeout != nullptr && raw_timeout[0] != '\0') {
    std::string_view const view(raw_timeout);
    std::int64_t parsed = 0;
    auto const [ptr, ec] = std::from_chars(view.data(), view.data() + view.size(), parsed);
    if (ec == std::errc{} && ptr == view.data() + view.size() && parsed >= 250 &&
        parsed <= 3600000) {
      config.turn_timeout = std::chrono::milliseconds(parsed);
    }
  }
  return config;
}

bool detect_git_repository(std::filesystem::path const& workspace_path) {
  std::error_code ec;
  if (workspace_path.empty() || !std::filesystem::is_directory(workspace_path, ec) || ec) {
    return false;
  }
  std::filesystem::path current = workspace_path;
  while (!current.empty()) {
    if (is_valid_git_entry(current)) {
      return true;
    }
    std::filesystem::path const parent = current.parent_path();
    if (parent == current) {
      break;
    }
    current = parent;
  }
  return false;
}

AsyncGitWorktreeProbe::AsyncGitWorktreeProbe(AsyncGitWorktreeProbe&& other) noexcept
    : child_pid(other.child_pid),
      stdout_fd(std::move(other.stdout_fd)),
      deadline(other.deadline),
      reap_deadline(other.reap_deadline),
      structural_fallback_result(other.structural_fallback_result),
      pipe_eof(other.pipe_eof),
      terminating(other.terminating),
      shutdown_reap_attempted(other.shutdown_reap_attempted),
      suppress_move_kill_for_test(other.suppress_move_kill_for_test),
      bytes_drained(other.bytes_drained),
      output(std::move(other.output)),
      completed_result(other.completed_result) {
  unreaped_pids.splice(unreaped_pids.end(), other.unreaped_pids);
  reserved_pid_slot.splice(reserved_pid_slot.end(), other.reserved_pid_slot);
  other.child_pid = base::ProcessId(-1);
  other.pipe_eof = true;
  other.terminating = false;
  other.shutdown_reap_attempted = false;
  other.suppress_move_kill_for_test = false;
}

AsyncGitWorktreeProbe& AsyncGitWorktreeProbe::operator=(AsyncGitWorktreeProbe&& other) noexcept {
  if (this != &other) {
    // R8-M3 + R9-M3 + R10-M6: Kill & reap our existing child(ren) under bounded wait; if any PID
    // still survives the deadline, transfer it into unreaped_pids using the pre-allocated
    // reserved_pid_slot node and splice other's list with O(1) noexcept unbounded retention!
    if (!suppress_move_kill_for_test) {
      force_kill_and_reap_on_shutdown();
    }
    retain_active_child_in_reserved_slot();

    child_pid = other.child_pid;
    unreaped_pids.splice(unreaped_pids.end(), other.unreaped_pids);
    reserved_pid_slot.clear();
    reserved_pid_slot.splice(reserved_pid_slot.end(), other.reserved_pid_slot);
    stdout_fd = std::move(other.stdout_fd);
    deadline = other.deadline;
    reap_deadline = other.reap_deadline;
    structural_fallback_result = other.structural_fallback_result;
    pipe_eof = other.pipe_eof;
    terminating = other.terminating;
    shutdown_reap_attempted = other.shutdown_reap_attempted;
    suppress_move_kill_for_test = other.suppress_move_kill_for_test;
    bytes_drained = other.bytes_drained;
    output = std::move(other.output);
    completed_result = other.completed_result;

    other.child_pid = base::ProcessId(-1);
    other.pipe_eof = true;
    other.terminating = false;
    other.shutdown_reap_attempted = false;
    other.suppress_move_kill_for_test = false;
  }
  return *this;
}

AsyncGitWorktreeProbe::~AsyncGitWorktreeProbe() {
  if (shutdown_reap_attempted) {
    // Shared batch shutdown already spent its bounded wait deadline; perform only a single
    // nonblocking reap pass here so clearing a vector of probes NEVER multiplies destructor waits!
    static_cast<void>(try_reap_nonblocking());
    return;
  }
  force_kill_and_reap_on_shutdown();
}

void AsyncGitWorktreeProbe::retain_active_child_in_reserved_slot() noexcept {
  reap_unreaped_pids_nonblocking();
  if (child_pid.value() <= 0) {
    return;
  }
  if (!reserved_pid_slot.empty()) {
    reserved_pid_slot.front() = child_pid;
    unreaped_pids.splice(unreaped_pids.end(), reserved_pid_slot, reserved_pid_slot.begin());
  }
  child_pid = base::ProcessId(-1);
}

void AsyncGitWorktreeProbe::reap_unreaped_pids_nonblocking() noexcept {
  for (auto it = unreaped_pids.begin(); it != unreaped_pids.end();) {
    pid_t const pid = it->value();
    if (pid <= 0) {
      it = unreaped_pids.erase(it);
      continue;
    }
    int ignored_status = 0;
    pid_t w = -1;
    do {
      w = ::waitpid(pid, &ignored_status, WNOHANG);
    } while (w < 0 && errno == EINTR);
    if (w == pid || (w < 0 && errno == ECHILD)) {
      it = unreaped_pids.erase(it);
      continue;
    }
    ++it;
  }
}

void AsyncGitWorktreeProbe::begin_shutdown_kill() noexcept {
  stdout_fd.reset();
  pipe_eof = true;
  terminating = true;
  if (child_pid.value() > 0) {
    static_cast<void>(::kill(-child_pid.value(), SIGKILL));
  }
  for (base::ProcessId const retained : unreaped_pids) {
    if (retained.value() > 0) {
      static_cast<void>(::kill(-retained.value(), SIGKILL));
    }
  }
}

bool AsyncGitWorktreeProbe::try_reap_nonblocking() noexcept {
  reap_unreaped_pids_nonblocking();
  if (child_pid.value() > 0) {
    pid_t const pid = child_pid.value();
    int ignored_status = 0;
    pid_t w = -1;
    do {
      w = ::waitpid(pid, &ignored_status, WNOHANG);
    } while (w < 0 && errno == EINTR);
    if (w == pid || (w < 0 && errno == ECHILD)) {
      child_pid = base::ProcessId(-1);
    }
  }
  return child_pid.value() <= 0 && unreaped_pids.empty();
}

void AsyncGitWorktreeProbe::force_kill_and_reap_all_on_shutdown(
    std::vector<AsyncGitWorktreeProbe*> const& probes) noexcept {
  for (AsyncGitWorktreeProbe* const probe : probes) {
    if (probe != nullptr) {
      probe->shutdown_reap_attempted = true;
      probe->begin_shutdown_kill();
    }
  }
  auto const shared_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
  while (true) {
    bool all_reaped = true;
    for (AsyncGitWorktreeProbe* const probe : probes) {
      if (probe != nullptr && !probe->try_reap_nonblocking()) {
        all_reaped = false;
      }
    }
    if (all_reaped || std::chrono::steady_clock::now() >= shared_deadline) {
      return;
    }
    ::poll(nullptr, 0, 2);
  }
}

void AsyncGitWorktreeProbe::force_kill_and_reap_on_shutdown() noexcept {
  shutdown_reap_attempted = true;
  begin_shutdown_kill();
  if (try_reap_nonblocking()) {
    return;
  }
  auto const wait_limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
  while (!try_reap_nonblocking()) {
    if (std::chrono::steady_clock::now() >= wait_limit) {
      return;
    }
    ::poll(nullptr, 0, 2);
  }
}

AsyncGitWorktreeProbe AsyncGitWorktreeProbe::start(std::filesystem::path const& workspace_path,
                                                   bool const structural_fallback,
                                                   std::chrono::milliseconds const timeout) {
  AsyncGitWorktreeProbe probe;
  probe.structural_fallback_result = structural_fallback;
  std::chrono::milliseconds const bounded_timeout =
      std::clamp(timeout, std::chrono::milliseconds(50), std::chrono::milliseconds(5000));
  probe.deadline = std::chrono::steady_clock::now() + bounded_timeout;

  std::array<int, 2> raw_pipe{-1, -1};
  if (::pipe2(raw_pipe.data(), O_CLOEXEC) != 0) {
    probe.completed_result = structural_fallback;
    probe.pipe_eof = true;
    return probe;
  }
  base::OwnedFileDescriptor read_end{base::FileDescriptor(raw_pipe[0])};
  base::OwnedFileDescriptor write_end{base::FileDescriptor(raw_pipe[1])};

  // Prepare all exec arguments strictly before fork() so the child performs only async-signal-safe
  // syscalls in a potentially multithreaded parent process.
  char const* const git_env = std::getenv("MOE_DISCUSSION_GIT_EXECUTABLE");
  std::string git_exe = (git_env != nullptr && git_env[0] != '\0') ? std::string(git_env) : "git";
  std::string arg_c = "-C";
  std::string path_arg = workspace_path.string();
  std::string arg_rev_parse = "rev-parse";
  std::string arg_work_tree = "--is-inside-work-tree";
  std::array<char*, 6> argv = {git_exe.data(),       arg_c.data(),         path_arg.data(),
                               arg_rev_parse.data(), arg_work_tree.data(), nullptr};
  int const child_read_fd = read_end.get().value();
  int const child_write_fd = write_end.get().value();

  // R11-L1: Pre-allocate the reserved PID slot strictly BEFORE fork() so an allocation failure
  // can never unwind after acquiring a live child process without probe ownership.
  probe.reserved_pid_slot.emplace_back(-1);
  base::ProcessId const child(::fork());
  if (child.is_error()) {
    probe.reserved_pid_slot.clear();
    probe.completed_result = structural_fallback;
    probe.pipe_eof = true;
    return probe;
  }
  if (child.is_child_process()) {
    static_cast<void>(::setpgid(0, 0));
    static_cast<void>(::close(child_read_fd));
    int const devnull = ::open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      static_cast<void>(::dup2(devnull, STDIN_FILENO));
      static_cast<void>(::dup2(devnull, STDERR_FILENO));
      if (devnull > STDERR_FILENO) {
        static_cast<void>(::close(devnull));
      }
    }
    static_cast<void>(::dup2(child_write_fd, STDOUT_FILENO));
    static_cast<void>(::close(child_write_fd));
    ::execvp(argv[0], argv.data());
    ::_exit(127);
  }

  static_cast<void>(::setpgid(child.value(), child.value()));
  write_end.reset();
  int const flags = ::fcntl(read_end.get().value(), F_GETFL, 0);
  if (flags >= 0) {
    static_cast<void>(::fcntl(read_end.get().value(), F_SETFL, flags | O_NONBLOCK));
  }
  probe.child_pid = child;
  probe.stdout_fd = std::move(read_end);
  return probe;
}

std::optional<base::FileDescriptor> AsyncGitWorktreeProbe::poll_descriptor() const noexcept {
  if (completed_result.has_value() || terminating || pipe_eof || !stdout_fd.valid()) {
    return std::nullopt;
  }
  return stdout_fd.get();
}

void AsyncGitWorktreeProbe::begin_termination(
    std::chrono::steady_clock::time_point const now) noexcept {
  stdout_fd.reset();
  pipe_eof = true;
  if (child_pid.value() <= 0) {
    terminating = false;
    completed_result = false;
    return;
  }
  pid_t const pid = child_pid.value();
  if (!terminating) {
    terminating = true;
    reap_deadline = now + std::chrono::milliseconds(500);
    // Kill the entire probe process group immediately (non-blocking) so grandchildren holding
    // inherited fds or spinning in the background are terminated cleanly without sleeping.
    static_cast<void>(::kill(-pid, SIGKILL));
  }
  int ignored_status = 0;
  pid_t const w = ::waitpid(pid, &ignored_status, WNOHANG);
  if (w == pid || (w < 0 && errno == ECHILD)) {
    child_pid = base::ProcessId(-1);
    terminating = false;
    completed_result = false;
  }
}

void AsyncGitWorktreeProbe::cancel() noexcept {
  // R6-M1: Nonblocking cancellation — signal SIGKILL to the process group and attempt a single
  // WNOHANG reap without ever sleeping on the parent event loop. Callers continue polling via
  // poll_step() until the direct child is definitively reaped.
  begin_termination(std::chrono::steady_clock::now());
}

std::optional<bool> AsyncGitWorktreeProbe::poll_step(
    std::chrono::steady_clock::time_point const now, bool const shutdown_requested) {
  reap_unreaped_pids_nonblocking();
  if (completed_result.has_value()) {
    return completed_result;
  }
  if (child_pid.value() <= 0) {
    completed_result = terminating ? false : structural_fallback_result;
    return completed_result;
  }
  if (terminating) {
    begin_termination(now);
    if (completed_result.has_value()) {
      return completed_result;
    }
    if (now >= reap_deadline) {
      // Re-issue SIGKILL and keep child_pid retained until waitpid definitively reaps it (R6-M1).
      static_cast<void>(::kill(-child_pid.value(), SIGKILL));
      reap_deadline = now + std::chrono::milliseconds(500);
    }
    if (shutdown_requested) {
      completed_result = false;
      return completed_result;
    }
    return std::nullopt;
  }
  if (shutdown_requested || now >= deadline) {
    begin_termination(now);
    if (shutdown_requested && !completed_result.has_value()) {
      completed_result = false;
    }
    return completed_result;
  }
  if (!pipe_eof && stdout_fd.valid()) {
    std::array<char, 512> buffer{};
    std::size_t step_read = 0U;
    while (step_read < MAX_GIT_PROBE_STEP_BYTES) {
      if (std::chrono::steady_clock::now() >= deadline) {
        begin_termination(std::chrono::steady_clock::now());
        return completed_result;
      }
      ssize_t const count = ::read(stdout_fd.get().value(), buffer.data(), buffer.size());
      if (count > 0) {
        auto const n = static_cast<std::size_t>(count);
        step_read += n;
        bytes_drained += n;
        if (output.size() < 256U) {
          std::size_t const take = std::min(n, 256U - output.size());
          output.append(buffer.data(), take);
        }
        if (bytes_drained > MAX_GIT_PROBE_STDOUT_BYTES) {
          begin_termination(now);
          return completed_result;
        }
        continue;
      }
      if (count == 0) {
        pipe_eof = true;
        stdout_fd.reset();
        break;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      pipe_eof = true;
      stdout_fd.reset();
      break;
    }
  }
  if (!pipe_eof) {
    return std::nullopt;
  }

  int status = 0;
  pid_t const pid = child_pid.value();
  pid_t const w = ::waitpid(pid, &status, WNOHANG);
  if (w == 0 || (w < 0 && errno == EINTR)) {
    return std::nullopt;
  }
  if (w == pid || (w < 0 && errno == ECHILD)) {
    child_pid = base::ProcessId(-1);
  } else {
    return std::nullopt;
  }
  // Kill any lingering grandchildren in the probe process group after the direct child exits.
  static_cast<void>(::kill(-pid, SIGKILL));
  if (w != pid || !WIFEXITED(status)) {
    completed_result = false;
    return completed_result;
  }
  int const code = WEXITSTATUS(status);
  if (code == 127) {
    completed_result = structural_fallback_result;
  } else {
    completed_result = code == 0 && base::trim_ascii_whitespace(output) == "true";
  }
  return completed_result;
}

DiscussionWorkspaceValidation validate_discussion_workspace_path(
    DiscussionLocationInput const& input) {
  // R13-M4: Preserve authoritative filesystem paths byte-for-byte (including directories whose
  // names end in literal whitespace); only treat empty/whitespace-only input as missing.
  std::string raw_path_str(input.workspace_path);
  if (base::trim_ascii_whitespace(raw_path_str).empty()) {
    return {.error = "Discussion workspace directory is required."};
  }
  if (raw_path_str == "~" || raw_path_str.starts_with("~/")) {
    char const* const home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') {
      return {.error = "Cannot expand '~' without HOME set."};
    }
    if (raw_path_str == "~") {
      raw_path_str = home;
    } else {
      raw_path_str = std::string(home) + raw_path_str.substr(1U);
    }
  }

  std::filesystem::path const raw_path(raw_path_str);
  if (!raw_path.is_absolute()) {
    return {.error = "Discussion workspace must be an absolute directory path."};
  }

  std::error_code ec;
  if (!std::filesystem::exists(raw_path, ec) || ec) {
    return {.error = "Discussion workspace directory does not exist: " + raw_path.string()};
  }
  if (!std::filesystem::is_directory(raw_path, ec) || ec) {
    return {.error = "Discussion workspace path is not a directory: " + raw_path.string()};
  }

  std::filesystem::path resolved = std::filesystem::weakly_canonical(raw_path, ec);
  if (ec || resolved.empty()) {
    resolved = raw_path.lexically_normal();
  }

  std::string label = base::trim_ascii_whitespace(std::string(input.tray_label));
  if (label.empty()) {
    label = resolved.filename().string();
    if (label.empty()) {
      label = resolved.string();
    }
  }
  // R14-M2: Treat authoritative tray keys (including path-derived "worktree:/tmp/project ")
  // as opaque identifiers — only fall back when empty or whitespace-only.
  std::string key(input.tray_key);
  if (base::trim_ascii_whitespace(key).empty()) {
    key = "external:" + resolved.string();
  }

  bool const structural_git = detect_git_repository(resolved);
  return DiscussionWorkspaceValidation{
      .location =
          DiscussionLocation{
              .tray_key = std::move(key),
              .tray_label = std::move(label),
              .workspace_path = std::move(resolved),
              .is_git_repository = false,
          },
      .structural_git_candidate = structural_git,
      .error = std::nullopt,
  };
}

DiscussionLocationResolution resolve_discussion_location(DiscussionLocationInput const& input) {
  DiscussionWorkspaceValidation validated = validate_discussion_workspace_path(input);
  if (!validated.location.has_value()) {
    return {.location = std::nullopt, .error = std::move(validated.error)};
  }
  if (validated.structural_git_candidate) {
    validated.location->is_git_repository = probe_git_worktree_capability(
        validated.location->workspace_path, true, input.shutdown_check, input.git_probe_timeout);
  }
  return DiscussionLocationResolution{
      .location = std::move(validated.location),
      .error = std::nullopt,
  };
}

DiscussionTranscriptPage slice_discussion_transcript(
    Discussion const& discussion, DiscussionTranscriptPageRequest const& request) {
  std::size_t const clamped_turns = std::clamp<std::size_t>(
      request.max_turns == 0U ? DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS : request.max_turns, 1U,
      MAX_DISCUSSION_TRANSCRIPT_PAGE_TURNS);
  std::size_t const clamped_bytes = std::clamp<std::size_t>(
      request.max_bytes == 0U ? MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES : request.max_bytes, 4096U,
      MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES);

  std::size_t const start_index = std::min(request.from_index, discussion.turns.size());
  bool const start_aux_continuation =
      request.from_aux_continuation && start_index < discussion.turns.size();
  std::size_t const start_prose_offset =
      (!start_aux_continuation && start_index < discussion.turns.size())
          ? std::min(request.from_prose_byte_offset, discussion.turns[start_index].prose.size())
          : 0U;

  DiscussionTranscriptPage page{
      .discussion_id = discussion.id,
      .total_turns = discussion.turns.size(),
      .from_index = start_index,
      .from_prose_byte_offset = start_prose_offset,
      .from_aux_continuation = start_aux_continuation,
      .from_aux_byte_offset = start_aux_continuation ? request.from_aux_byte_offset : 0U,
      .next_index = start_index,
      .next_prose_byte_offset = start_prose_offset,
      .next_aux_continuation = false,
      .next_aux_byte_offset = 0U,
      .has_more = false,
      .turns = {},
  };

  std::size_t const envelope_overhead_bytes =
      512U + estimate_json_string_bytes(discussion.id.value()) + request.extra_envelope_bytes;
  std::size_t used_bytes = envelope_overhead_bytes;

  // R6-M4: Lossless auxiliary metadata & diagnostics continuation stream for turns whose inline
  // fields were compacted on page 1.
  if (start_aux_continuation) {
    DiscussionTurn const& original = discussion.turns[start_index];
    std::string const full_aux = format_turn_auxiliary_blob(original);
    std::size_t const aux_offset = std::min(request.from_aux_byte_offset, full_aux.size());
    page.from_aux_byte_offset = aux_offset;

    DiscussionTurn copy = original;
    copy.prose.clear();
    copy.stderr_diagnostics.clear();
    copy.brief.reset();
    copy.disputed_decision.reset();
    copy.evidence.reset();
    copy.resolution_condition.reset();
    copy.hard_block_reason.reset();
    copy.refs.clear();
    copy.working_assumptions.clear();

    std::size_t const non_aux_bytes = estimate_turn_json_bytes(copy) + 96U;
    std::size_t const budget_left = (used_bytes + non_aux_bytes < clamped_bytes)
                                        ? (clamped_bytes - used_bytes - non_aux_bytes)
                                        : 16U;
    std::size_t const remaining_for_aux =
        std::min<std::size_t>(MAX_SINGLE_TRANSCRIPT_TURN_BYTES, budget_left);
    std::size_t end_aux_offset = aux_offset;
    std::string aux_chunk =
        slice_utf8_for_json_budget(full_aux, aux_offset, remaining_for_aux, end_aux_offset);
    bool const more_aux_in_turn = end_aux_offset < full_aux.size();

    page.turns.push_back(DiscussionTranscriptPageTurn{
        .turn = std::move(copy),
        .prose_byte_offset = original.prose.size(),
        .prose_total_bytes = original.prose.size(),
        .prose_truncated = false,
        .stderr_truncated = more_aux_in_turn && !original.stderr_diagnostics.empty(),
        .diagnostics_truncated = more_aux_in_turn,
        .aux_continuation = std::move(aux_chunk),
        .aux_byte_offset = aux_offset,
        .aux_total_bytes = full_aux.size(),
    });
    if (more_aux_in_turn) {
      page.next_index = start_index;
      page.next_prose_byte_offset = 0U;
      page.next_aux_continuation = true;
      page.next_aux_byte_offset = end_aux_offset;
      page.has_more = true;
      return page;
    }
    page.next_index = start_index + 1U;
    page.next_prose_byte_offset = 0U;
    page.next_aux_continuation = false;
    page.next_aux_byte_offset = 0U;
    page.has_more = page.next_index < discussion.turns.size();
    return page;
  }

  for (std::size_t index = start_index;
       index < discussion.turns.size() && page.turns.size() < clamped_turns; ++index) {
    DiscussionTurn const& original = discussion.turns[index];
    std::size_t const prose_offset = (index == start_index) ? start_prose_offset : 0U;
    bool const is_continuation = prose_offset > 0U;

    DiscussionTurn copy = original;
    copy.prose.clear();
    bool stderr_truncated = false;
    bool diagnostics_truncated = false;
    std::size_t const available_page_bytes =
        clamped_bytes > envelope_overhead_bytes ? (clamped_bytes - envelope_overhead_bytes) : 512U;
    std::size_t const max_aux_total = std::min<std::size_t>(
        available_page_bytes / 3U, std::max<std::size_t>(256U, available_page_bytes / 3U));
    if (is_continuation) {
      copy.stderr_diagnostics.clear();
      copy.brief.reset();
      copy.disputed_decision.reset();
      copy.evidence.reset();
      copy.resolution_condition.reset();
      copy.hard_block_reason.reset();
      copy.refs.clear();
      copy.working_assumptions.clear();
    } else {
      compact_turn_inline_aux(copy, max_aux_total, stderr_truncated, diagnostics_truncated);
    }

    std::size_t non_prose_bytes = estimate_turn_json_bytes(copy);
    if (!page.turns.empty() && used_bytes + non_prose_bytes + 512U > clamped_bytes) {
      break;
    }
    if (page.turns.empty() && used_bytes + non_prose_bytes + 256U > clamped_bytes) {
      copy.stderr_diagnostics.clear();
      if (!original.stderr_diagnostics.empty()) {
        stderr_truncated = true;
      }
      if (copy.brief.has_value() || copy.disputed_decision.has_value() ||
          copy.evidence.has_value() || copy.resolution_condition.has_value() ||
          copy.hard_block_reason.has_value() || !copy.refs.empty() ||
          !copy.working_assumptions.empty()) {
        diagnostics_truncated = true;
      }
      copy.brief.reset();
      copy.disputed_decision.reset();
      copy.evidence.reset();
      copy.resolution_condition.reset();
      copy.hard_block_reason.reset();
      copy.refs.clear();
      copy.working_assumptions.clear();
      non_prose_bytes = estimate_turn_json_bytes(copy);
    }

    std::size_t const budget_left = (used_bytes + non_prose_bytes < clamped_bytes)
                                        ? (clamped_bytes - used_bytes - non_prose_bytes)
                                        : 16U;
    std::size_t const remaining_for_prose =
        std::min<std::size_t>(MAX_SINGLE_TRANSCRIPT_TURN_BYTES, budget_left);
    std::size_t end_offset = prose_offset;
    copy.prose =
        slice_utf8_for_json_budget(original.prose, prose_offset, remaining_for_prose, end_offset);
    bool const more_prose_in_turn = end_offset < original.prose.size();
    std::size_t const turn_bytes = estimate_turn_json_bytes(copy);

    if (!page.turns.empty() && used_bytes + turn_bytes > clamped_bytes) {
      break;
    }

    used_bytes += turn_bytes;
    page.turns.push_back(DiscussionTranscriptPageTurn{
        .turn = std::move(copy),
        .prose_byte_offset = prose_offset,
        .prose_total_bytes = original.prose.size(),
        .prose_truncated = more_prose_in_turn,
        .stderr_truncated = stderr_truncated,
        .diagnostics_truncated = diagnostics_truncated,
        .aux_continuation = {},
        .aux_byte_offset = 0U,
        .aux_total_bytes = 0U,
    });

    if (more_prose_in_turn) {
      page.next_index = index;
      page.next_prose_byte_offset = end_offset;
      page.next_aux_continuation = false;
      page.next_aux_byte_offset = 0U;
      page.has_more = true;
      return page;
    }

    bool const needs_aux_continuation =
        is_continuation
            ? turn_aux_was_compacted_on_first_page(original, clamped_bytes, envelope_overhead_bytes)
            : (stderr_truncated || diagnostics_truncated);
    if (needs_aux_continuation && !format_turn_auxiliary_blob(original).empty()) {
      page.next_index = index;
      page.next_prose_byte_offset = 0U;
      page.next_aux_continuation = true;
      page.next_aux_byte_offset = 0U;
      page.has_more = true;
      return page;
    }

    page.next_index = index + 1U;
    page.next_prose_byte_offset = 0U;
    page.next_aux_continuation = false;
    page.next_aux_byte_offset = 0U;
  }

  page.has_more = page.next_index < discussion.turns.size();
  return page;
}

std::string build_discussion_handoff_prompt(Discussion const& discussion) {
  std::ostringstream out;
  out << "Implement the agreed design for: " << discussion.topic << "\n";
  out << "Workspace: " << discussion.location.workspace_path.string() << " ("
      << (discussion.location.is_git_repository ? "Git repository" : "Non-Git directory") << ")\n";
  out << "Discussion status: " << discussion_resolution_status_label(discussion.resolution_status)
      << "\n\n";

  if (!discussion.current_brief.empty()) {
    out << "## Executive Brief\n" << discussion.current_brief << "\n\n";
  }

  if (!discussion.working_assumptions.empty()) {
    out << "## Working Assumptions\n";
    for (std::string const& assumption : discussion.working_assumptions) {
      out << "- " << assumption << "\n";
    }
    out << "\n";
  }

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  if (!summaries.empty()) {
    out << "## Decision Points\n";
    for (DiscussionPointSummary const& summary : summaries) {
      out << "- [" << discussion_point_consensus_label(summary.consensus) << "] "
          << summary.point.title << " (" << summary.point.id.value()
          << "): " << summary.point.recommendation << "\n";
      for (DiscussionPointStance const& stance : summary.stances) {
        if (stance.stance == DiscussionPointStanceKind::DISSENT) {
          out << "  - Dissent (" << agent_provider_display_name(stance.provider)
              << "): " << stance.rationale;
          if (stance.alternative.has_value()) {
            out << " | Alternative: " << *stance.alternative;
          }
          out << "\n";
        }
      }
    }
    out << "\n";
  }

  if (!discussion.batched_user_decisions.empty()) {
    out << "## Open User Decisions To Respect\n";
    for (DiscussionUserDecision const& dec : discussion.batched_user_decisions) {
      out << "- (" << dec.id << ") " << dec.question;
      if (!dec.recommendation.empty()) {
        out << " [Recommended: " << dec.recommendation << "]";
      }
      out << "\n";
    }
    out << "\n";
  }

  if (!discussion.current_refs.empty()) {
    out << "## Key References\n";
    for (std::string const& ref : discussion.current_refs) {
      out << "- " << ref << "\n";
    }
    out << "\n";
  }

  out << "Proceed with a minimal, well-tested implementation in this workspace.";
  return out.str();
}

std::optional<std::string> discussion_handoff_ineligible_reason(Discussion const& discussion) {
  if (discussion.state == AgentSessionState::ARCHIVED) {
    return "Archived discussions cannot be handed off.";
  }
  if (discussion.state == AgentSessionState::WORKING || discussion.burst_in_progress) {
    return "Wait for the active burst to finish before handing off.";
  }
  switch (discussion.resolution_status) {
    case DiscussionResolutionStatus::VERIFIED:
    case DiscussionResolutionStatus::SYNTHESIZED:
    case DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT:
      break;
    case DiscussionResolutionStatus::IN_PROGRESS:
      return "Wait for the discussion to settle before handing off.";
    case DiscussionResolutionStatus::UNVERIFIED_PENDING:
      return discussion.mode == DiscussionMode::SYNTHESIS
                 ? "Wait for synthesis to finish before handing off."
                 : "Wait for peer verification before handing off.";
    case DiscussionResolutionStatus::NEEDS_USER_DECISION:
      return "Answer the pending user decision(s) and settle before handing off.";
    case DiscussionResolutionStatus::OPERATIONAL_FAILURE:
      return "Resolve the operational failure before handing off.";
    case DiscussionResolutionStatus::INTERRUPTED:
      return "Resume and settle the interrupted discussion before handing off.";
  }
  if (std::ranges::any_of(discussion.nudges,
                          [](DiscussionUserNudge const& item) { return !item.addressed; })) {
    return "Pending user nudge has not been incorporated yet.";
  }
  if (base::trim_ascii_whitespace(discussion.current_brief).empty()) {
    return "Discussion has no agreed brief to hand off.";
  }
  return std::nullopt;
}

DiscussionManager DiscussionManager::load(std::filesystem::path store_path,
                                          DiscussionProviderCommandConfig config,
                                          DiscussionTimestamp const now) {
  DiscussionStore store_value(std::move(store_path));
  DiscussionStoreSnapshot snapshot = store_value.load_snapshot();
  std::vector<Discussion>& raw = snapshot.discussions;
  bool any_reconciled = false;
  for (Discussion& discussion : raw) {
    if (reconcile_discussion_restart(discussion, now)) {
      any_reconciled = true;
    }
  }
  std::uint64_t const next_seq = next_sequence_from_discussions(raw);
  DiscussionManager manager(std::move(store_value), std::move(raw),
                            std::move(snapshot.unified_priority_order), std::move(config),
                            next_seq);
  if (any_reconciled) {
    static_cast<void>(manager.try_persist("reconcile discussions after restart"));
  }
  return manager;
}

DiscussionManager DiscussionManager::load_or_recover(std::filesystem::path const& store_path,
                                                     DiscussionProviderCommandConfig config,
                                                     DiscussionTimestamp const now) {
  DiscussionStore store_value(store_path);
  DiscussionStoreSnapshot snapshot;
  bool recovered_from_corrupt = false;
  std::optional<std::string> blocked_reason;
  try {
    snapshot = store_value.load_snapshot();
  } catch (DiscussionStoreCorruptError const& error) {
    std::cerr << "workspace_parent: corrupt discussion store (" << store_path.string()
              << "): " << error.what() << "\n";
    std::error_code exists_ec;
    bool const file_exists = std::filesystem::exists(store_path, exists_ec) && !exists_ec;
    if (file_exists) {
      std::error_code rename_error;
      std::filesystem::path backup = store_path;
      backup += ".corrupt";
      if (std::filesystem::exists(backup, exists_ec) && !exists_ec) {
        backup = store_path;
        backup += ".corrupt." + std::to_string(now.milliseconds_since_epoch());
      }
      std::filesystem::rename(store_path, backup, rename_error);
      if (rename_error) {
        throw std::runtime_error("failed to back up corrupt discussion store (" +
                                 store_path.string() + "): " + rename_error.message());
      }
    }
    recovered_from_corrupt = true;
    snapshot = {};
  } catch (DiscussionStoreUnsupportedFormatError const& error) {
    std::cerr << "workspace_parent: unsupported discussion store format (" << store_path.string()
              << "): " << error.what() << "\n";
    blocked_reason =
        "Discussion store uses an unsupported format version; original store preserved read-only.";
    snapshot = {};
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: unreadable discussion store (" << store_path.string()
              << "): " << error.what() << "\n";
    blocked_reason =
        "Discussion store could not be read; original store preserved until error is resolved.";
    snapshot = {};
  }

  std::vector<Discussion>& raw = snapshot.discussions;
  bool any_reconciled = false;
  for (Discussion& discussion : raw) {
    if (reconcile_discussion_restart(discussion, now)) {
      any_reconciled = true;
    }
  }
  std::uint64_t const next_seq = next_sequence_from_discussions(raw);
  DiscussionManager manager(std::move(store_value), std::move(raw),
                            std::move(snapshot.unified_priority_order), std::move(config),
                            next_seq);
  if (blocked_reason.has_value()) {
    manager.persistence_blocked_reason = *blocked_reason;
    manager.set_status_notice(*blocked_reason);
  } else if (recovered_from_corrupt) {
    manager.set_status_notice("Recovered from corrupt discussions store");
  } else if (any_reconciled) {
    static_cast<void>(manager.try_persist("reconcile discussions after restart"));
  }
  return manager;
}

DiscussionManager::DiscussionManager(DiscussionStore store_value,
                                     std::vector<Discussion> discussions_value,
                                     std::vector<std::string> unified_priority_order_value,
                                     DiscussionProviderCommandConfig config_value,
                                     std::uint64_t const next_sequence_value)
    : store(std::move(store_value)),
      discussions(std::move(discussions_value)),
      persisted_unified_priority_order(std::move(unified_priority_order_value)),
      provider_config(std::move(config_value)),
      worker(std::make_unique<DiscussionTurnWorker>()),
      next_sequence(next_sequence_value) {}

void DiscussionManager::update_persisted_priority_order(std::vector<std::string> order) {
  if (order == persisted_unified_priority_order) {
    return;
  }
  persisted_unified_priority_order = std::move(order);
  static_cast<void>(try_persist("update queue priority order"));
}

void DiscussionManager::remove_persisted_priority_for_discussion(DiscussionId const& id) {
  std::string const entry = "disc:" + id.value();
  std::erase(persisted_unified_priority_order, entry);
}

Discussion* DiscussionManager::find_mutable(DiscussionId const& id) {
  auto const it =
      std::ranges::find_if(discussions, [&id](Discussion const& item) { return item.id == id; });
  return it != discussions.end() ? &(*it) : nullptr;
}

Discussion const* DiscussionManager::find(DiscussionId const& id) const {
  auto const it =
      std::ranges::find_if(discussions, [&id](Discussion const& item) { return item.id == id; });
  return it != discussions.end() ? &(*it) : nullptr;
}

DiscussionId DiscussionManager::allocate_discussion_id() {
  return DiscussionId("disc-" + std::to_string(next_sequence++));
}

bool DiscussionManager::try_persist(std::string_view const context) {
  if (persistence_blocked_reason.has_value()) {
    set_status_notice(*persistence_blocked_reason);
    return false;
  }
  try {
    store.save(discussions, persisted_unified_priority_order);
    return true;
  } catch (std::exception const& error) {
    std::string const message =
        "Failed to save discussions (" + std::string(context) + "): " + error.what();
    std::cerr << "workspace_parent: " << message << "\n";
    set_status_notice(message);
    return false;
  }
}

void DiscussionManager::seed_live_progress(DiscussionId const& id, std::uint64_t const attempt_id,
                                           std::string initial_activity,
                                           DiscussionTimestamp const now) {
  DiscussionLiveProgress progress{
      .attempt_id = attempt_id,
      .current_activity = std::move(initial_activity),
      .recent_activities = {},
      .updated_at = now,
      .step_count = 0U,
  };
  live_progress_by_id.insert_or_assign(id.value(), std::move(progress));
}

void DiscussionManager::clear_live_progress(DiscussionId const& id) {
  live_progress_by_id.erase(id.value());
}

std::optional<DiscussionLiveProgress> DiscussionManager::live_progress(
    DiscussionId const& id) const {
  Discussion const* const discussion = find(id);
  if (discussion == nullptr || discussion->state != AgentSessionState::WORKING ||
      discussion->active_turns.empty()) {
    return std::nullopt;
  }
  auto const it = live_progress_by_id.find(id.value());
  if (it == live_progress_by_id.end()) {
    return std::nullopt;
  }
  bool const matches_active =
      std::ranges::any_of(discussion->active_turns, [&](DiscussionActiveTurn const& active) {
        return active.attempt_id == it->second.attempt_id;
      });
  if (!matches_active) {
    return std::nullopt;
  }
  return it->second;
}

bool DiscussionManager::maybe_dispatch_next(Discussion& discussion, DiscussionTimestamp const now) {
  if (worker->has_in_flight(discussion.id)) {
    return false;
  }
  std::vector<DiscussionDispatchPlan> plans = next_discussion_dispatches(discussion);
  if (plans.empty()) {
    return false;
  }
  Discussion const rollback_copy = discussion;
  mark_turns_dispatched(discussion, plans, now);
  if (discussion.active_turns.size() != plans.size()) {
    discussion = rollback_copy;
    return false;
  }
  for (std::size_t idx = 0U; idx < plans.size(); ++idx) {
    plans[idx].attempt_id = discussion.active_turns[idx].attempt_id;
  }
  std::uint64_t const primary_attempt_id = discussion.active_turns.front().attempt_id;
  Discussion const snapshot = discussion;
  if (!try_persist("dispatch turn")) {
    std::string const persist_error =
        notice.value_or("Failed to persist discussion turn dispatch.");
    static_cast<void>(apply_discussion_turn_failure(discussion,
                                                    DiscussionTurnFailureInput{
                                                        .attempt_id = primary_attempt_id,
                                                        .message = persist_error,
                                                        .stderr_diagnostics = persist_error,
                                                        .blocking_tool_denial = false,
                                                    },
                                                    now));
    if (pending_archive.has_value() && pending_archive->id == discussion.id) {
      pending_archive.reset();
    }
    return false;
  }
  std::vector<DiscussionTurnWorkerRequest> worker_requests;
  worker_requests.reserve(plans.size());
  for (DiscussionDispatchPlan const& plan : plans) {
    worker_requests.push_back(DiscussionTurnWorkerRequest{
        .discussion_id = discussion.id,
        .plan = plan,
        .discussion_snapshot = snapshot,
        .config = provider_config,
    });
  }
  try {
    if (!worker->start_turns(std::move(worker_requests))) {
      discussion = rollback_copy;
      static_cast<void>(try_persist("rollback deferred dispatch"));
      return false;
    }
  } catch (std::exception const& error) {
    worker->cancel(discussion.id);
    std::string const start_error =
        std::string("Failed to start discussion turn worker: ") + error.what();
    static_cast<void>(apply_discussion_turn_failure(discussion,
                                                    DiscussionTurnFailureInput{
                                                        .attempt_id = primary_attempt_id,
                                                        .message = start_error,
                                                        .stderr_diagnostics = error.what(),
                                                        .blocking_tool_denial = false,
                                                    },
                                                    now));
    if (pending_archive.has_value() && pending_archive->id == discussion.id) {
      pending_archive.reset();
    }
    set_status_notice(start_error);
    static_cast<void>(try_persist("worker start failure"));
    return false;
  }
  std::string initial_activity = "Starting turn...";
  if (plans.size() > 1U) {
    initial_activity = "Running " + std::to_string(plans.size()) + " contributors in parallel...";
  } else if (plans.front().role == DiscussionTurnRole::SYNTHESIZER) {
    initial_activity = "Synthesizing contributor drafts...";
  } else if (plans.front().role == DiscussionTurnRole::CONTRIBUTOR) {
    initial_activity = "Running contributor draft...";
  }
  seed_live_progress(discussion.id, primary_attempt_id, std::move(initial_activity), now);
  return true;
}

DiscussionCreateOutcome DiscussionManager::create_and_start(
    std::string topic, DiscussionLocation location, std::vector<AgentProvider> participants,
    DiscussionTimestamp const now, std::optional<std::string> ledger_item_id,
    DiscussionMode const mode, std::optional<AgentProvider> manager_provider,
    bool const autopilot_enabled, std::optional<AgentProvider> autopilot_implementer_provider) {
  notice.reset();
  std::string trimmed_topic = base::trim_ascii_whitespace(std::move(topic));
  if (trimmed_topic.empty()) {
    return {.error = "Discussion topic cannot be empty."};
  }
  if (location.workspace_path.empty() || !location.workspace_path.is_absolute()) {
    return {.error = "Discussion workspace must be an absolute directory path."};
  }
  if (store.conflicts_with_workspace(location.workspace_path)) {
    return {
        .error = "Discussion workspace cannot contain MOE's state directory (" +
                 store.path().parent_path().string() + "). Choose a project subdirectory instead.",
    };
  }
  if (participants.empty()) {
    participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX};
  }
  if (mode == DiscussionMode::SYNTHESIS && !manager_provider.has_value()) {
    manager_provider = AgentProvider::ANTIGRAVITY;
  }
  if (std::optional<std::string> const config_error =
          validate_discussion_mode_config(mode, manager_provider, participants);
      config_error.has_value()) {
    return {.error = config_error};
  }
  if (autopilot_implementer_provider.has_value()) {
    bool const eligible =
        (mode == DiscussionMode::SYNTHESIS && manager_provider == autopilot_implementer_provider) ||
        std::ranges::find(participants, *autopilot_implementer_provider) != participants.end();
    if (!eligible) {
      return {.error = "Autopilot implementer must be one of the discussion's providers."};
    }
  }

  std::uint64_t const previous_sequence = next_sequence;
  DiscussionId const id = allocate_discussion_id();
  Discussion created = create_discussion(
      DiscussionCreateRequest{
          .id = id,
          .topic = std::move(trimmed_topic),
          .location = std::move(location),
          .participants = std::move(participants),
          .mode = mode,
          .manager_provider = manager_provider,
          .autopilot_enabled = autopilot_enabled,
          .autopilot_implementer_provider = autopilot_implementer_provider,
      },
      now);
  if (ledger_item_id.has_value() && !ledger_item_id->empty()) {
    created.ledger_item_id = std::move(ledger_item_id);
  }
  discussions.push_back(std::move(created));
  Discussion& stored = discussions.back();
  if (!try_persist("create discussion")) {
    discussions.pop_back();
    next_sequence = previous_sequence;
    return {.error = notice.value_or("Failed to persist new discussion.")};
  }
  static_cast<void>(maybe_dispatch_next(stored, now));
  return {.id = id, .error = std::nullopt};
}

std::vector<DiscussionId> DiscussionManager::poll_completed_turns(DiscussionTimestamp const now) {
  std::vector<DiscussionTurnWorkerCompletion> completions = worker->take_completed();
  std::vector<DiscussionId> changed;

  // Group completions per discussion so same-batch parallel fan-out results reduce
  // deterministically (successes before failures ordered by attempt_id ascending), preserve
  // committed drafts on failure, cancel remaining siblings, persist once, and dispatch the next
  // step (e.g. manager SYNTHESIZER) at most once.
  struct CompletionBatch {
    DiscussionId discussion_id;
    std::vector<DiscussionTurnWorkerCompletion*> items;
  };
  std::vector<CompletionBatch> batches;
  for (DiscussionTurnWorkerCompletion& item : completions) {
    auto batch_it = std::ranges::find_if(batches, [&](CompletionBatch const& batch) {
      return batch.discussion_id == item.discussion_id;
    });
    if (batch_it == batches.end()) {
      batches.push_back(CompletionBatch{.discussion_id = item.discussion_id, .items = {&item}});
    } else {
      batch_it->items.push_back(&item);
    }
  }

  for (CompletionBatch& batch : batches) {
    Discussion* const discussion = find_mutable(batch.discussion_id);
    if (discussion == nullptr) {
      continue;
    }
    std::ranges::stable_sort(batch.items, [](DiscussionTurnWorkerCompletion const* lhs,
                                             DiscussionTurnWorkerCompletion const* rhs) {
      bool const lhs_ok = lhs->result.payload.has_value();
      bool const rhs_ok = rhs->result.payload.has_value();
      if (lhs_ok != rhs_ok) {
        return lhs_ok;
      }
      return lhs->plan.attempt_id < rhs->plan.attempt_id;
    });

    bool any_accepted = false;
    for (DiscussionTurnWorkerCompletion* const item_ptr : batch.items) {
      DiscussionTurnWorkerCompletion& item = *item_ptr;
      bool accepted = false;
      if (item.result.payload.has_value()) {
        accepted = apply_discussion_turn(
            *discussion,
            DiscussionTurnCommitInput{
                .attempt_id = item.plan.attempt_id,
                .provider = item.plan.provider,
                .role = item.plan.role,
                .payload = std::move(*item.result.payload),
                .stderr_diagnostics = std::move(item.result.stderr_diagnostics),
                .tool_denial_detected = item.result.tool_denial_detected,
                .dispatched_nudge_sequence = item.plan.max_nudge_sequence,
            },
            now);
      } else if (item.result.failure.has_value()) {
        item.result.failure->attempt_id = item.plan.attempt_id;
        accepted = apply_discussion_turn_failure(*discussion, *item.result.failure, now);
      }
      if (accepted) {
        any_accepted = true;
      }
    }

    if (!any_accepted) {
      continue;
    }
    if (discussion->active_turns.empty()) {
      if (discussion->state != AgentSessionState::WORKING) {
        worker->cancel(discussion->id);
      }
      clear_live_progress(discussion->id);
    } else {
      auto const prog_it = live_progress_by_id.find(discussion->id.value());
      bool const prog_still_active =
          prog_it != live_progress_by_id.end() &&
          std::ranges::any_of(discussion->active_turns, [&](DiscussionActiveTurn const& active) {
            return active.attempt_id == prog_it->second.attempt_id;
          });
      if (!prog_still_active) {
        seed_live_progress(discussion->id, discussion->active_turns.front().attempt_id,
                           "Waiting for remaining contributor...", now);
      }
    }
    if (pending_archive.has_value() && pending_archive->id == discussion->id &&
        discussion->state != AgentSessionState::WORKING) {
      pending_archive.reset();
    }

    if (std::ranges::find(changed, discussion->id) == changed.end()) {
      changed.push_back(discussion->id);
    }

    // Persist the reduced state once before dispatching the next step (e.g. manager SYNTHESIZER).
    static_cast<void>(try_persist("commit turn"));
    static_cast<void>(maybe_dispatch_next(*discussion, now));
  }

  // Drain completed coding review passes as well.
  std::vector<CodingReviewWorkerCompletion> review_completions = worker->take_completed_reviews();
  for (CodingReviewWorkerCompletion& item : review_completions) {
    Discussion* const discussion = find_mutable(item.discussion_id);
    if (discussion == nullptr) {
      continue;
    }
    bool accepted = false;
    if (item.snapshot_error.has_value()) {
      accepted = apply_coding_review_pass_failure(*discussion,
                                                  CodingReviewPassFailureInput{
                                                      .checkpoint_id = item.checkpoint_id,
                                                      .pass_number = item.pass_number,
                                                      .attempt_id = item.attempt_id,
                                                      .message = *item.snapshot_error,
                                                      .stderr_diagnostics = *item.snapshot_error,
                                                      .blocking_tool_denial = false,
                                                  },
                                                  now);
    } else if (item.snapshot.has_value() && item.result.payload.has_value()) {
      accepted = apply_coding_review_pass_result(
          *discussion,
          CodingReviewPassCommitInput{
              .checkpoint_id = item.checkpoint_id,
              .pass_number = item.pass_number,
              .attempt_id = item.attempt_id,
              .snapshot = std::move(*item.snapshot),
              .post_review_fingerprint = std::move(item.post_review_fingerprint),
              .payload = std::move(*item.result.payload),
              .stderr_diagnostics = std::move(item.result.stderr_diagnostics),
              .tool_denial_detected = item.result.tool_denial_detected,
          },
          now);
    } else if (item.result.failure.has_value()) {
      accepted = apply_coding_review_pass_failure(
          *discussion,
          CodingReviewPassFailureInput{
              .checkpoint_id = item.checkpoint_id,
              .pass_number = item.pass_number,
              .attempt_id = item.attempt_id,
              .message = item.result.failure->message,
              .stderr_diagnostics = item.result.failure->stderr_diagnostics,
              .blocking_tool_denial = item.result.failure->blocking_tool_denial,
          },
          now);
    }
    if (!accepted) {
      continue;
    }
    clear_live_progress(discussion->id);
    if (pending_archive.has_value() && pending_archive->id == discussion->id &&
        discussion->state != AgentSessionState::WORKING) {
      pending_archive.reset();
    }
    if (std::ranges::find(changed, discussion->id) == changed.end()) {
      changed.push_back(discussion->id);
    }
    static_cast<void>(try_persist("commit coding review pass"));
  }

  // After reaping any cancelled worker threads, dispatch deferred restarts (e.g. cancel+resume).
  for (Discussion& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED) {
      continue;
    }
    if (maybe_dispatch_next(discussion, now)) {
      if (std::ranges::find(changed, discussion.id) == changed.end()) {
        changed.push_back(discussion.id);
      }
    }
  }
  return changed;
}

std::vector<DiscussionId> DiscussionManager::poll_live_progress(DiscussionTimestamp const now) {
  std::vector<DiscussionTurnWorkerProgress> updates = worker->take_progress_updates();
  std::vector<DiscussionId> changed;
  constexpr std::size_t MAX_RECENT_ACTIVITIES = 6U;
  for (DiscussionTurnWorkerProgress& item : updates) {
    Discussion const* const discussion = find(item.discussion_id);
    if (discussion == nullptr || discussion->state != AgentSessionState::WORKING ||
        discussion->active_turns.empty()) {
      continue;
    }
    auto const active_it = std::ranges::find_if(
        discussion->active_turns,
        [&](DiscussionActiveTurn const& active) { return active.attempt_id == item.attempt_id; });
    if (active_it == discussion->active_turns.end()) {
      continue;
    }
    if (item.update.summary.empty()) {
      continue;
    }
    std::string summary = discussion->active_turns.size() > 1U
                              ? std::string(agent_provider_display_name(active_it->provider)) +
                                    ": " + item.update.summary
                              : item.update.summary;
    DiscussionLiveProgress& entry = live_progress_by_id[discussion->id.value()];
    bool const entry_in_current_batch = std::ranges::any_of(
        discussion->active_turns,
        [&](DiscussionActiveTurn const& active) { return active.attempt_id == entry.attempt_id; });
    if (!entry_in_current_batch) {
      entry = DiscussionLiveProgress{
          .attempt_id = item.attempt_id,
          .current_activity = {},
          .recent_activities = {},
          .updated_at = now,
          .step_count = 0U,
      };
    } else {
      entry.attempt_id = item.attempt_id;
    }
    if (item.update.counts_as_step) {
      ++entry.step_count;
    }
    entry.current_activity = summary;
    entry.updated_at = now;
    if (entry.recent_activities.empty() || entry.recent_activities.back() != summary) {
      entry.recent_activities.push_back(std::move(summary));
      if (entry.recent_activities.size() > MAX_RECENT_ACTIVITIES) {
        entry.recent_activities.erase(entry.recent_activities.begin());
      }
    }
    if (std::ranges::find(changed, discussion->id) == changed.end()) {
      changed.push_back(discussion->id);
    }
  }
  return changed;
}

bool DiscussionManager::nudge(DiscussionId const& id, std::string message,
                              std::vector<std::string> const& answered_decision_ids,
                              DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  std::string trimmed = base::trim_ascii_whitespace(std::move(message));
  if (trimmed.empty()) {
    set_status_notice("Enter a message or select a decision option before sending a nudge.");
    return false;
  }
  Discussion const rollback = *discussion;
  append_discussion_nudge(*discussion, std::move(trimmed), now, answered_decision_ids);
  if (!try_persist("nudge")) {
    *discussion = rollback;
    return false;
  }
  static_cast<void>(maybe_dispatch_next(*discussion, now));
  return true;
}

bool DiscussionManager::pause(DiscussionId const& id) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  pause_discussion(*discussion);
  static_cast<void>(try_persist("pause"));
  return true;
}

bool DiscussionManager::resume(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  resume_discussion(*discussion, now);
  if (!maybe_dispatch_next(*discussion, now)) {
    static_cast<void>(try_persist("resume"));
  }
  return true;
}

bool DiscussionManager::cancel_active_turn(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  worker->cancel(id);
  clear_live_progress(id);
  if (!cancel_active_coding_review_pass(*discussion, now)) {
    cancel_active_discussion_turn(*discussion, now);
  }
  if (pending_archive.has_value() && pending_archive->id == id) {
    pending_archive.reset();
  }
  static_cast<void>(try_persist("cancel"));
  return true;
}

bool DiscussionManager::retry(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (CodingReviewCheckpoint const* const latest = latest_review_checkpoint(*discussion);
      latest != nullptr && latest->status == ReviewCheckpointStatus::FAILED &&
      !discussion->burst_in_progress) {
    CodingReviewStartResult const started = start_coding_review(id, std::nullopt, now);
    return started.checkpoint_id.has_value();
  }
  if (!retry_discussion_turn(*discussion, now)) {
    return false;
  }
  if (!maybe_dispatch_next(*discussion, now)) {
    static_cast<void>(try_persist("retry"));
  }
  return true;
}

bool DiscussionManager::mark_seen(DiscussionId const& id, std::uint64_t const summary_revision,
                                  DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (!mark_discussion_seen(*discussion, summary_revision, now)) {
    return false;
  }
  static_cast<void>(try_persist("mark seen"));
  return true;
}

bool DiscussionManager::set_autopilot(DiscussionId const& id,
                                      DiscussionAutopilotUpdate const& update,
                                      DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  if (update.update_implementer_provider && update.implementer_provider.has_value()) {
    std::vector<AgentProvider> const eligible = discussion_eligible_providers(*discussion);
    if (std::ranges::find(eligible, *update.implementer_provider) == eligible.end()) {
      set_status_notice("Autopilot implementer must be one of this discussion's providers.");
      return false;
    }
  }
  bool const was_enabled = discussion->autopilot_enabled;
  bool changed = (discussion->autopilot_enabled != update.enabled);
  discussion->autopilot_enabled = update.enabled;
  if (!was_enabled && update.enabled && discussion->autopilot_handoff_attempted_revision != 0U) {
    discussion->autopilot_handoff_attempted_revision = 0U;
    changed = true;
  }
  if (update.update_implementer_provider &&
      discussion->autopilot_implementer_provider != update.implementer_provider) {
    discussion->autopilot_implementer_provider = update.implementer_provider;
    changed = true;
  }
  if (!changed) {
    return true;
  }
  ++discussion->summary_revision;
  discussion->last_activity_at = now;
  if (discussion->state == AgentSessionState::SEEN_IDLE) {
    discussion->last_seen_summary_revision = discussion->summary_revision;
  }
  return try_persist("update autopilot");
}

bool DiscussionManager::mark_autopilot_handoff_attempted(DiscussionId const& id,
                                                         std::uint64_t const summary_revision,
                                                         DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  discussion->autopilot_handoff_attempted_revision = summary_revision;
  discussion->last_activity_at = now;
  return try_persist("mark autopilot handoff attempted");
}

AgentArchiveOutcome DiscussionManager::request_archive(DiscussionId const& id,
                                                       DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return AgentArchiveOutcome::NOT_FOUND;
  }
  if (discussion->state == AgentSessionState::WORKING) {
    if (pending_archive.has_value() && pending_archive->id != id) {
      Discussion const* const existing_pending = find(pending_archive->id);
      if (existing_pending != nullptr && existing_pending->state == AgentSessionState::WORKING) {
        set_status_notice("Confirm or cancel pending archive of " + pending_archive->id.value() +
                          " first.");
        return AgentArchiveOutcome::NEEDS_CONFIRMATION;
      }
    }
    pending_archive = DiscussionPendingArchive{
        .id = id,
        .generation = next_archive_generation++,
    };
    return AgentArchiveOutcome::NEEDS_CONFIRMATION;
  }
  worker->cancel(id);
  archive_discussion(*discussion, now);
  remove_persisted_priority_for_discussion(id);
  if (open_id == id) {
    open_id.reset();
  }
  if (pending_archive.has_value() && pending_archive->id == id) {
    pending_archive.reset();
  }
  static_cast<void>(try_persist("archive"));
  return AgentArchiveOutcome::ARCHIVED;
}

bool DiscussionManager::resolve_archive_confirmation(
    DiscussionArchiveConfirmationInput const& input, DiscussionTimestamp const now) {
  if (!pending_archive.has_value()) {
    return false;
  }
  if (input.expected_id.has_value() && *input.expected_id != pending_archive->id) {
    return false;
  }
  if (input.expected_generation.has_value() &&
      *input.expected_generation != pending_archive->generation) {
    return false;
  }
  DiscussionId const target = pending_archive->id;
  pending_archive.reset();
  if (!input.confirmed) {
    return true;
  }
  Discussion* const discussion = find_mutable(target);
  if (discussion == nullptr) {
    return true;
  }
  worker->cancel(target);
  archive_discussion(*discussion, now);
  remove_persisted_priority_for_discussion(target);
  if (open_id == target) {
    open_id.reset();
  }
  static_cast<void>(try_persist("confirm archive"));
  return true;
}

bool DiscussionManager::resolve_archive_confirmation(bool const confirmed,
                                                     DiscussionTimestamp const now) {
  return resolve_archive_confirmation(DiscussionArchiveConfirmationInput{.confirmed = confirmed},
                                      now);
}

std::size_t DiscussionManager::archive_tray(std::string_view const tray_key,
                                            DiscussionTimestamp const now) {
  std::size_t archived = 0U;
  for (Discussion& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED ||
        discussion.location.tray_key != tray_key) {
      continue;
    }
    worker->cancel(discussion.id);
    archive_discussion(discussion, now);
    remove_persisted_priority_for_discussion(discussion.id);
    if (open_id == discussion.id) {
      open_id.reset();
    }
    if (pending_archive.has_value() && pending_archive->id == discussion.id) {
      pending_archive.reset();
    }
    ++archived;
  }
  if (archived > 0U) {
    static_cast<void>(try_persist("archive tray"));
  }
  return archived;
}

std::size_t DiscussionManager::archive_idle_discussions(DiscussionIdleExpiry const& expiry) {
  std::size_t archived = 0U;
  for (Discussion& discussion : discussions) {
    if (discussion.state != AgentSessionState::SEEN_IDLE) {
      continue;
    }
    if (discussion.last_activity_at.milliseconds_since_epoch() >
        expiry.cutoff.milliseconds_since_epoch()) {
      continue;
    }
    worker->cancel(discussion.id);
    archive_discussion(discussion, expiry.archived_at);
    remove_persisted_priority_for_discussion(discussion.id);
    if (open_id == discussion.id) {
      open_id.reset();
    }
    if (pending_archive.has_value() && pending_archive->id == discussion.id) {
      pending_archive.reset();
    }
    ++archived;
  }
  if (archived > 0U) {
    static_cast<void>(try_persist("archive idle discussions"));
  }
  return archived;
}

bool DiscussionManager::reopen_archived(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (!reopen_archived_discussion(*discussion, now)) {
    return false;
  }
  static_cast<void>(try_persist("reopen archived"));
  return true;
}

bool DiscussionManager::record_handoff(DiscussionId const& id, AgentProvider const provider,
                                       std::string approved_prompt, AgentSessionId session_id,
                                       DiscussionTimestamp const now,
                                       std::uint64_t const expected_summary_revision,
                                       std::optional<std::string> implementer_start_commit) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  if (expected_summary_revision > 0U && discussion->summary_revision != expected_summary_revision) {
    return false;
  }
  discussion->bound_implementer_provider = provider;
  discussion->approved_handoff_prompt = std::move(approved_prompt);
  discussion->bound_implementer_session_id = std::move(session_id);
  if (implementer_start_commit.has_value() && !implementer_start_commit->empty()) {
    discussion->implementer_start_commit = std::move(implementer_start_commit);
  }
  discussion->last_activity_at = now;
  ++discussion->summary_revision;
  discussion->handoff_summary_revision = discussion->summary_revision;
  if (discussion->state == AgentSessionState::SEEN_IDLE) {
    discussion->last_seen_summary_revision = discussion->summary_revision;
  }
  return try_persist("record handoff");
}

CodingReviewStartResult DiscussionManager::start_coding_review(
    DiscussionId const& id, std::optional<std::string> test_output, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return {.error = "Discussion not found."};
  }
  if (worker->has_in_flight(id)) {
    return {.error = "A turn or review pass is already in flight for this discussion."};
  }
  Discussion const rollback = *discussion;
  CodingReviewStartResult started = start_coding_review_checkpoint(*discussion, now);
  if (!started.checkpoint_id.has_value()) {
    return started;
  }
  if (!try_persist("start coding review")) {
    *discussion = rollback;
    return {.error = notice.value_or("Failed to persist coding review checkpoint.")};
  }
  CodingReviewCheckpoint const* const latest = latest_review_checkpoint(*discussion);
  if (latest == nullptr || !worker->start_coding_review(CodingReviewWorkerRequest{
                               .discussion_id = discussion->id,
                               .checkpoint_id = *started.checkpoint_id,
                               .pass_number = started.pass_number,
                               .attempt_id = started.attempt_id,
                               .discussion_snapshot = *discussion,
                               .checkpoint_snapshot = *latest,
                               .test_output = std::move(test_output),
                               .config = provider_config,
                           })) {
    *discussion = rollback;
    static_cast<void>(try_persist("rollback failed coding review dispatch"));
    return {.error = "Unable to start coding review worker."};
  }
  seed_live_progress(discussion->id, started.attempt_id,
                     "Capturing workspace diff & starting review...", now);
  return started;
}

CodingReviewDeliveryResult DiscussionManager::deliver_review_findings(
    DiscussionId const& id, CheckpointId const& checkpoint_id, std::uint32_t const pass_number,
    SnapshotFingerprint const& current_fingerprint, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return {.ok = false, .stale = false, .error = "Discussion not found."};
  }
  CodingReviewDeliveryResult const res = record_review_findings_delivered(
      *discussion, checkpoint_id, pass_number, current_fingerprint, now);
  static_cast<void>(try_persist("deliver review findings"));
  return res;
}

bool DiscussionManager::mark_review_stale(DiscussionId const& id, CheckpointId const& checkpoint_id,
                                          std::uint32_t const pass_number, std::string reason,
                                          DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (!mark_review_checkpoint_stale(*discussion, checkpoint_id, pass_number, std::move(reason),
                                    now)) {
    return false;
  }
  static_cast<void>(try_persist("mark review stale"));
  return true;
}

DiscussionManager::ReviewReplyDispatchResult DiscussionManager::handle_implementer_review_reply(
    ImplementerReviewReplyInput input, DiscussionTimestamp const now) {
  Discussion* target = nullptr;
  for (Discussion& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED) {
      continue;
    }
    CodingReviewCheckpoint const* const latest = latest_review_checkpoint(discussion);
    if (latest != nullptr && latest->id == input.checkpoint_id &&
        latest->implementer_session_id == input.session_id) {
      target = &discussion;
      break;
    }
  }
  if (target == nullptr) {
    // Fallback check: matching checkpoint_id with wrong session_id gives clearer mismatch error.
    for (Discussion& discussion : discussions) {
      if (discussion.state == AgentSessionState::ARCHIVED) {
        continue;
      }
      CodingReviewCheckpoint const* const latest = latest_review_checkpoint(discussion);
      if (latest != nullptr && latest->id == input.checkpoint_id) {
        target = &discussion;
        break;
      }
    }
  }
  if (target == nullptr) {
    return {.ok = false, .text = {}, .error = "unknown or inactive review checkpoint"};
  }

  if (input.kind == ReviewReplyKind::FIXED && !input.current_snapshot_fingerprint.has_value()) {
    DiscussionSnapshotCaptureResult const snap =
        capture_discussion_snapshot(DiscussionSnapshotRequest{
            .workspace_path = target->location.workspace_path,
            .explicit_base_commit = target->explicit_diff_base,
            .implementer_start_commit = target->implementer_start_commit,
        });
    if (snap.snapshot.has_value()) {
      input.current_snapshot_fingerprint = snap.snapshot->fingerprint;
    }
  }

  Discussion const rollback = *target;
  ImplementerReviewReplyOutcome const outcome = apply_implementer_review_reply(*target, input, now);
  if (outcome.status == ImplementerReviewReplyStatus::REJECTED_STALE_OR_MISMATCH) {
    return {.ok = false, .text = {}, .error = outcome.message};
  }
  if (outcome.status == ImplementerReviewReplyStatus::DUPLICATE_IGNORED) {
    return {.ok = true, .text = "duplicate_ignored", .error = {}};
  }
  if (!try_persist("implementer review reply")) {
    *target = rollback;
    return {.ok = false,
            .text = {},
            .error = notice.value_or("failed to persist implementer review reply")};
  }
  if (outcome.status == ImplementerReviewReplyStatus::ACCEPTED_DISPATCH_REVIEW) {
    CodingReviewCheckpoint const* const latest = latest_review_checkpoint(*target);
    if (latest != nullptr && !worker->has_in_flight(target->id)) {
      std::optional<std::string> test_excerpt;
      if (!input.tests_run.empty()) {
        std::ostringstream t_out;
        for (std::string const& t : input.tests_run) {
          t_out << t << "\n";
        }
        test_excerpt = t_out.str();
      }
      if (worker->start_coding_review(CodingReviewWorkerRequest{
              .discussion_id = target->id,
              .checkpoint_id = latest->id,
              .pass_number = outcome.next_pass_number,
              .attempt_id = outcome.next_attempt_id,
              .discussion_snapshot = *target,
              .checkpoint_snapshot = *latest,
              .test_output = std::move(test_excerpt),
              .config = provider_config,
          })) {
        seed_live_progress(target->id, outcome.next_attempt_id,
                           "Capturing updated diff & starting re-review...", now);
      }
    }
  }
  return {.ok = true, .text = "accepted", .error = {}, .updated_discussion_id = target->id};
}

std::optional<DiscussionId> DiscussionManager::handle_implementer_stop_hook(
    AgentSessionId const& session_id, DiscussionTimestamp const now) {
  for (Discussion& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED) {
      continue;
    }
    CodingReviewCheckpoint* const latest = latest_review_checkpoint(discussion);
    if (latest != nullptr && latest->implementer_session_id == session_id &&
        latest->status == ReviewCheckpointStatus::AWAITING_IMPLEMENTER) {
      std::optional<SnapshotFingerprint> current_fp;
      DiscussionSnapshotCaptureResult const snap =
          capture_discussion_snapshot(DiscussionSnapshotRequest{
              .workspace_path = discussion.location.workspace_path,
              .explicit_base_commit = discussion.explicit_diff_base,
              .implementer_start_commit = discussion.implementer_start_commit,
          });
      if (snap.snapshot.has_value()) {
        current_fp = snap.snapshot->fingerprint;
      }
      if (!moe::parent::handle_implementer_stop_hook(discussion, session_id, current_fp, now)) {
        continue;
      }
      if (latest->status == ReviewCheckpointStatus::READY_FOR_MANUAL_RECHECK &&
          discussion.autopilot_enabled && !discussion.paused) {
        if (latest->pass_number < MAX_AUTOPILOT_REVIEW_PASSES &&
            latest->burst_turns_completed < MAX_DISCUSSION_TURNS_PER_BURST &&
            !worker->has_in_flight(discussion.id)) {
          Discussion const rollback = discussion;
          CodingReviewStartResult const started =
              advance_coding_review_pass_on_stop(discussion, now);
          if (started.checkpoint_id.has_value()) {
            CodingReviewCheckpoint const* const updated_latest =
                latest_review_checkpoint(discussion);
            if (try_persist("autopilot advance coding review") && updated_latest != nullptr &&
                worker->start_coding_review(CodingReviewWorkerRequest{
                    .discussion_id = discussion.id,
                    .checkpoint_id = *started.checkpoint_id,
                    .pass_number = started.pass_number,
                    .attempt_id = started.attempt_id,
                    .discussion_snapshot = discussion,
                    .checkpoint_snapshot = *updated_latest,
                    .test_output = std::nullopt,
                    .config = provider_config,
                })) {
              seed_live_progress(discussion.id, started.attempt_id,
                                 "Autopilot: capturing updated diff & starting pass " +
                                     std::to_string(started.pass_number) + "...",
                                 now);
              return discussion.id;
            }
            discussion = rollback;
          }
        } else if (latest->pass_number >= MAX_AUTOPILOT_REVIEW_PASSES ||
                   latest->burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
          latest->status_notice = "Autopilot review cap reached (" +
                                  std::to_string(MAX_AUTOPILOT_REVIEW_PASSES) +
                                  " passes) -- run Review diff manually or inspect pane.";
          discussion.status_detail = latest->status_notice;
        }
      }
      static_cast<void>(try_persist("implementer stop hook fallback"));
      return discussion.id;
    }

    bool const eligible_initial_or_followup_review =
        discussion.bound_implementer_session_id == session_id && discussion.autopilot_enabled &&
        !discussion.paused && discussion.state != AgentSessionState::WORKING &&
        discussion.active_turns.empty() && !worker->has_in_flight(discussion.id) &&
        discussion.location.is_git_repository &&
        resolve_coding_reviewer_provider(discussion).has_value() &&
        (latest == nullptr || latest->status == ReviewCheckpointStatus::VERIFIED ||
         latest->status == ReviewCheckpointStatus::STALE);
    if (!eligible_initial_or_followup_review) {
      continue;
    }
    DiscussionSnapshotCaptureResult const snap =
        capture_discussion_snapshot(DiscussionSnapshotRequest{
            .workspace_path = discussion.location.workspace_path,
            .explicit_base_commit = discussion.explicit_diff_base,
            .implementer_start_commit = discussion.implementer_start_commit,
        });
    if (!snap.snapshot.has_value() || !snap.snapshot->has_changes) {
      continue;
    }
    if (latest != nullptr && latest->snapshot_fingerprint == snap.snapshot->fingerprint) {
      continue;
    }
    CodingReviewStartResult const started = start_coding_review(discussion.id, std::nullopt, now);
    if (started.checkpoint_id.has_value()) {
      return discussion.id;
    }
  }
  return std::nullopt;
}

bool DiscussionManager::has_bound_implementer_session(AgentSessionId const& session_id) const {
  return std::ranges::any_of(discussions, [&session_id](Discussion const& discussion) {
    return discussion.bound_implementer_session_id == session_id;
  });
}

std::optional<DiscussionId> DiscussionManager::find_discussion_by_bound_implementer(
    AgentSessionId const& session_id) const {
  auto const it = std::ranges::find_if(discussions, [&session_id](Discussion const& discussion) {
    return discussion.state != AgentSessionState::ARCHIVED &&
           discussion.bound_implementer_session_id == session_id;
  });
  if (it == discussions.end()) {
    return std::nullopt;
  }
  return it->id;
}

void DiscussionManager::set_open_discussion(std::optional<DiscussionId> id) {
  if (!id.has_value()) {
    open_id.reset();
    return;
  }
  if (find(*id) != nullptr) {
    open_id = std::move(id);
  }
}

std::vector<Discussion const*> DiscussionManager::active_discussions() const {
  std::vector<Discussion const*> out;
  for (Discussion const& discussion : discussions) {
    if (discussion.state != AgentSessionState::ARCHIVED) {
      out.push_back(&discussion);
    }
  }
  return out;
}

std::vector<Discussion const*> DiscussionManager::archived_discussions() const {
  std::vector<Discussion const*> out;
  for (Discussion const& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED) {
      out.push_back(&discussion);
    }
  }
  return out;
}

std::vector<Discussion const*> DiscussionManager::all_discussions() const {
  std::vector<Discussion const*> out;
  out.reserve(discussions.size());
  for (Discussion const& discussion : discussions) {
    out.push_back(&discussion);
  }
  return out;
}

void DiscussionManager::set_status_notice(std::string text) {
  if (text.empty()) {
    clear_status_notice();
  } else {
    notice = std::move(text);
    notice_updated_at = std::chrono::steady_clock::now();
  }
}

}  // namespace moe::parent
