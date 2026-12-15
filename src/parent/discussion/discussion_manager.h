#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/base/process_id.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_provider_runner.h"
#include "src/parent/discussion/discussion_review_reducer.h"
#include "src/parent/discussion/discussion_snapshot.h"
#include "src/parent/discussion/discussion_store.h"
#include "src/parent/discussion/discussion_turn_worker.h"

namespace moe::parent {

inline constexpr std::size_t DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS = 10U;
inline constexpr std::size_t MAX_DISCUSSION_TRANSCRIPT_PAGE_TURNS = 25U;
inline constexpr std::size_t MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES = std::size_t{256} * 1024U;
inline constexpr std::size_t MAX_SINGLE_TRANSCRIPT_TURN_BYTES = std::size_t{64} * 1024U;
inline constexpr std::int64_t DISCUSSION_IDLE_EXPIRY_MS =
    std::int64_t{14} * std::int64_t{24} * std::int64_t{60} * std::int64_t{60} * std::int64_t{1000};

using DiscussionShutdownCheckFn = bool (*)();

[[nodiscard]] DiscussionTimestamp current_discussion_timestamp();
[[nodiscard]] DiscussionProviderCommandConfig configured_discussion_provider_config();
[[nodiscard]] bool detect_git_repository(std::filesystem::path const& workspace_path);

struct DiscussionLocationInput {
  std::string_view tray_key;
  std::string_view tray_label;
  std::string_view workspace_path;
  DiscussionShutdownCheckFn shutdown_check = nullptr;
  std::chrono::milliseconds git_probe_timeout = std::chrono::milliseconds(1500);
};

struct DiscussionLocationResolution {
  std::optional<DiscussionLocation> location = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

struct DiscussionWorkspaceValidation {
  std::optional<DiscussionLocation> location = std::nullopt;
  bool structural_git_candidate = false;
  std::optional<std::string> error = std::nullopt;
};

[[nodiscard]] DiscussionWorkspaceValidation validate_discussion_workspace_path(
    DiscussionLocationInput const& input);

class AsyncGitWorktreeProbe {
 public:
  AsyncGitWorktreeProbe() = default;
  AsyncGitWorktreeProbe(AsyncGitWorktreeProbe const&) = delete;
  AsyncGitWorktreeProbe& operator=(AsyncGitWorktreeProbe const&) = delete;
  AsyncGitWorktreeProbe(AsyncGitWorktreeProbe&& other) noexcept;
  AsyncGitWorktreeProbe& operator=(AsyncGitWorktreeProbe&& other) noexcept;
  ~AsyncGitWorktreeProbe();

  [[nodiscard]] static AsyncGitWorktreeProbe start(
      std::filesystem::path const& workspace_path, bool structural_fallback,
      std::chrono::milliseconds timeout = std::chrono::milliseconds(1500));

  [[nodiscard]] std::optional<base::FileDescriptor> poll_descriptor() const noexcept;
  [[nodiscard]] std::optional<bool> poll_step(std::chrono::steady_clock::time_point now,
                                              bool shutdown_requested);
  void cancel() noexcept;
  void begin_shutdown_kill() noexcept;
  [[nodiscard]] bool try_reap_nonblocking() noexcept;
  void force_kill_and_reap_on_shutdown() noexcept;
  static void force_kill_and_reap_all_on_shutdown(
      std::vector<AsyncGitWorktreeProbe*> const& probes) noexcept;

 private:
  friend struct AsyncGitWorktreeProbeTestPeer;
  void begin_termination(std::chrono::steady_clock::time_point now) noexcept;
  void retain_active_child_in_reserved_slot() noexcept;
  void reap_unreaped_pids_nonblocking() noexcept;

  base::ProcessId child_pid{-1};
  // R10-M6: Each started probe pre-allocates one node in reserved_pid_slot outside noexcept
  // boundaries so move-assignment can transfer unbounded surviving PIDs via O(1) noexcept splice()
  // without fixed-capacity abandonment or heap allocation.
  std::list<base::ProcessId> unreaped_pids;
  std::list<base::ProcessId> reserved_pid_slot;
  base::OwnedFileDescriptor stdout_fd;
  std::chrono::steady_clock::time_point deadline;
  std::chrono::steady_clock::time_point reap_deadline;
  bool structural_fallback_result = false;
  bool pipe_eof = false;
  bool terminating = false;
  bool shutdown_reap_attempted = false;
  bool suppress_move_kill_for_test = false;
  std::size_t bytes_drained = 0U;
  std::string output;
  std::optional<bool> completed_result;
};

[[nodiscard]] DiscussionLocationResolution resolve_discussion_location(
    DiscussionLocationInput const& input);

struct DiscussionTranscriptPageRequest {
  std::size_t from_index = 0U;
  std::size_t from_prose_byte_offset = 0U;
  bool from_aux_continuation = false;
  std::size_t from_aux_byte_offset = 0U;
  std::size_t max_turns = DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS;
  std::size_t max_bytes = MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES;
  std::size_t extra_envelope_bytes = 0U;
};

struct DiscussionTranscriptPageTurn {
  DiscussionTurn turn;
  std::size_t prose_byte_offset = 0U;
  std::size_t prose_total_bytes = 0U;
  bool prose_truncated = false;
  bool stderr_truncated = false;
  bool diagnostics_truncated = false;
  std::string aux_continuation;
  std::size_t aux_byte_offset = 0U;
  std::size_t aux_total_bytes = 0U;
};

struct DiscussionTranscriptPage {
  DiscussionId discussion_id;
  std::size_t total_turns = 0U;
  std::size_t from_index = 0U;
  std::size_t from_prose_byte_offset = 0U;
  bool from_aux_continuation = false;
  std::size_t from_aux_byte_offset = 0U;
  std::size_t next_index = 0U;
  std::size_t next_prose_byte_offset = 0U;
  bool next_aux_continuation = false;
  std::size_t next_aux_byte_offset = 0U;
  bool has_more = false;
  std::vector<DiscussionTranscriptPageTurn> turns;
};

[[nodiscard]] DiscussionTranscriptPage slice_discussion_transcript(
    Discussion const& discussion, DiscussionTranscriptPageRequest const& request = {});

[[nodiscard]] std::string build_discussion_handoff_prompt(Discussion const& discussion);
[[nodiscard]] std::optional<std::string> discussion_handoff_ineligible_reason(
    Discussion const& discussion);

struct DiscussionCreateOutcome {
  std::optional<DiscussionId> id = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

struct DiscussionPendingArchive {
  DiscussionId id;
  std::uint64_t generation = 0U;
};

struct DiscussionArchiveConfirmationInput {
  bool confirmed = false;
  std::optional<DiscussionId> expected_id = std::nullopt;
  std::optional<std::uint64_t> expected_generation = std::nullopt;
};

struct DiscussionIdleExpiry {
  DiscussionTimestamp cutoff = DiscussionTimestamp(0);
  DiscussionTimestamp archived_at = DiscussionTimestamp(0);
};

struct DiscussionAutopilotUpdate {
  bool enabled = false;
  bool update_implementer_provider = false;
  std::optional<AgentProvider> implementer_provider = std::nullopt;
};

class DiscussionManager {
 public:
  [[nodiscard]] static DiscussionManager load(
      std::filesystem::path store_path,
      DiscussionProviderCommandConfig config = configured_discussion_provider_config(),
      DiscussionTimestamp now = current_discussion_timestamp());
  [[nodiscard]] static DiscussionManager load_or_recover(
      std::filesystem::path const& store_path,
      DiscussionProviderCommandConfig config = configured_discussion_provider_config(),
      DiscussionTimestamp now = current_discussion_timestamp());

  DiscussionManager(DiscussionManager const&) = delete;
  DiscussionManager& operator=(DiscussionManager const&) = delete;
  DiscussionManager(DiscussionManager&&) noexcept = default;
  DiscussionManager& operator=(DiscussionManager&&) noexcept = default;
  ~DiscussionManager() = default;

  [[nodiscard]] DiscussionCreateOutcome create_and_start(
      std::string topic, DiscussionLocation location, std::vector<AgentProvider> participants,
      DiscussionTimestamp now, std::optional<std::string> ledger_item_id = std::nullopt,
      DiscussionMode mode = DiscussionMode::SYNTHESIS,
      std::optional<AgentProvider> manager_provider = std::nullopt, bool autopilot_enabled = false,
      std::optional<AgentProvider> autopilot_implementer_provider = std::nullopt);

  [[nodiscard]] std::vector<DiscussionId> poll_completed_turns(DiscussionTimestamp now);
  [[nodiscard]] std::vector<DiscussionId> poll_live_progress(DiscussionTimestamp now);
  [[nodiscard]] std::optional<DiscussionLiveProgress> live_progress(DiscussionId const& id) const;

  [[nodiscard]] bool nudge(DiscussionId const& id, std::string message,
                           std::vector<std::string> const& answered_decision_ids,
                           DiscussionTimestamp now);
  [[nodiscard]] bool pause(DiscussionId const& id);
  [[nodiscard]] bool resume(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool cancel_active_turn(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool retry(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool mark_seen(DiscussionId const& id, std::uint64_t summary_revision,
                               DiscussionTimestamp now);
  [[nodiscard]] bool set_autopilot(DiscussionId const& id, DiscussionAutopilotUpdate const& update,
                                   DiscussionTimestamp now);
  [[nodiscard]] bool mark_autopilot_handoff_attempted(DiscussionId const& id,
                                                      std::uint64_t summary_revision,
                                                      DiscussionTimestamp now);

  [[nodiscard]] AgentArchiveOutcome request_archive(DiscussionId const& id,
                                                    DiscussionTimestamp now);
  [[nodiscard]] bool resolve_archive_confirmation(DiscussionArchiveConfirmationInput const& input,
                                                  DiscussionTimestamp now);
  [[nodiscard]] bool resolve_archive_confirmation(bool confirmed, DiscussionTimestamp now);
  void cancel_archive_confirmation() noexcept { pending_archive.reset(); }
  [[nodiscard]] std::optional<DiscussionId> pending_archive_confirmation() const noexcept {
    return pending_archive.has_value() ? std::optional<DiscussionId>(pending_archive->id)
                                       : std::nullopt;
  }
  [[nodiscard]] std::optional<DiscussionPendingArchive> const& pending_archive_details()
      const noexcept {
    return pending_archive;
  }

  [[nodiscard]] std::size_t archive_tray(std::string_view tray_key, DiscussionTimestamp now);
  [[nodiscard]] std::size_t archive_idle_discussions(DiscussionIdleExpiry const& expiry);
  [[nodiscard]] bool reopen_archived(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool has_in_flight_worker(DiscussionId const& id) const {
    return worker->has_in_flight(id);
  }
  void shutdown() {
    if (worker != nullptr) {
      worker->shutdown_and_join();
    }
  }
  [[nodiscard]] bool workspace_conflicts_with_store(
      std::filesystem::path const& workspace_path) const {
    return store.conflicts_with_workspace(workspace_path);
  }

  [[nodiscard]] bool record_handoff(
      DiscussionId const& id, AgentProvider provider, std::string approved_prompt,
      AgentSessionId session_id, DiscussionTimestamp now,
      std::uint64_t expected_summary_revision = 0U,
      std::optional<std::string> implementer_start_commit = std::nullopt);
  [[nodiscard]] bool has_bound_implementer_session(AgentSessionId const& session_id) const;
  [[nodiscard]] std::optional<DiscussionId> find_discussion_by_bound_implementer(
      AgentSessionId const& session_id) const;

  struct ReviewReplyDispatchResult {
    bool ok = false;
    std::string text;
    std::string error;
    std::optional<DiscussionId> updated_discussion_id = std::nullopt;
  };

  [[nodiscard]] CodingReviewStartResult start_coding_review(DiscussionId const& id,
                                                            std::optional<std::string> test_output,
                                                            DiscussionTimestamp now);
  [[nodiscard]] CodingReviewDeliveryResult deliver_review_findings(
      DiscussionId const& id, CheckpointId const& checkpoint_id, std::uint32_t pass_number,
      SnapshotFingerprint const& current_fingerprint, DiscussionTimestamp now);
  [[nodiscard]] bool mark_review_stale(DiscussionId const& id, CheckpointId const& checkpoint_id,
                                       std::uint32_t pass_number, std::string reason,
                                       DiscussionTimestamp now);
  [[nodiscard]] ReviewReplyDispatchResult handle_implementer_review_reply(
      ImplementerReviewReplyInput input, DiscussionTimestamp now);
  [[nodiscard]] std::optional<DiscussionId> handle_implementer_stop_hook(
      AgentSessionId const& session_id, DiscussionTimestamp now);

  void set_open_discussion(std::optional<DiscussionId> id);
  [[nodiscard]] std::optional<DiscussionId> const& open_discussion_id() const noexcept {
    return open_id;
  }

  [[nodiscard]] std::vector<std::string> const& persisted_priority_order() const noexcept {
    return persisted_unified_priority_order;
  }
  void update_persisted_priority_order(std::vector<std::string> order);

  [[nodiscard]] Discussion const* find(DiscussionId const& id) const;
  [[nodiscard]] std::vector<Discussion const*> active_discussions() const;
  [[nodiscard]] std::vector<Discussion const*> archived_discussions() const;
  [[nodiscard]] std::vector<Discussion const*> all_discussions() const;

  [[nodiscard]] base::FileDescriptor notification_descriptor() const noexcept {
    return worker->notification_descriptor();
  }

  [[nodiscard]] std::optional<std::string> const& status_notice() const noexcept { return notice; }
  [[nodiscard]] std::chrono::steady_clock::time_point status_notice_updated_at() const noexcept {
    return notice_updated_at;
  }
  void set_status_notice(std::string text);
  void clear_status_notice() noexcept {
    notice.reset();
    notice_updated_at = {};
  }
  [[nodiscard]] bool is_persistence_blocked() const noexcept {
    return persistence_blocked_reason.has_value();
  }
  void set_worker_start_hook_for_test(std::function<void()> hook) {
    worker->set_before_start_hook_for_test(std::move(hook));
  }

 private:
  DiscussionManager(DiscussionStore store_value, std::vector<Discussion> discussions_value,
                    std::vector<std::string> unified_priority_order_value,
                    DiscussionProviderCommandConfig config_value,
                    std::uint64_t next_sequence_value);

  [[nodiscard]] Discussion* find_mutable(DiscussionId const& id);
  [[nodiscard]] DiscussionId allocate_discussion_id();
  void remove_persisted_priority_for_discussion(DiscussionId const& id);
  bool maybe_dispatch_next(Discussion& discussion, DiscussionTimestamp now);
  bool try_persist(std::string_view context);

  void seed_live_progress(DiscussionId const& id, std::uint64_t attempt_id,
                          std::string initial_activity, DiscussionTimestamp now);
  void clear_live_progress(DiscussionId const& id);

  DiscussionStore store;
  std::vector<Discussion> discussions;
  std::vector<std::string> persisted_unified_priority_order;
  DiscussionProviderCommandConfig provider_config;
  std::unique_ptr<DiscussionTurnWorker> worker;
  std::unordered_map<std::string, DiscussionLiveProgress> live_progress_by_id;
  std::uint64_t next_sequence = 1U;
  std::uint64_t next_archive_generation = 1U;
  std::optional<DiscussionId> open_id;
  std::optional<DiscussionPendingArchive> pending_archive;
  std::optional<std::string> notice;
  std::chrono::steady_clock::time_point notice_updated_at;
  std::optional<std::string> persistence_blocked_reason;
};

}  // namespace moe::parent
