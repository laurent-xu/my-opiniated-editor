#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_provider_runner.h"
#include "src/parent/discussion/discussion_store.h"
#include "src/parent/discussion/discussion_turn_worker.h"

namespace moe::parent {

inline constexpr std::size_t DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS = 10U;
inline constexpr std::size_t MAX_DISCUSSION_TRANSCRIPT_PAGE_TURNS = 25U;
inline constexpr std::size_t MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES = std::size_t{256} * 1024U;
inline constexpr std::size_t MAX_SINGLE_TRANSCRIPT_TURN_BYTES = std::size_t{64} * 1024U;

[[nodiscard]] DiscussionTimestamp current_discussion_timestamp();
[[nodiscard]] DiscussionProviderCommandConfig configured_discussion_provider_config();
[[nodiscard]] bool detect_git_repository(std::filesystem::path const& workspace_path);

struct DiscussionLocationInput {
  std::string_view tray_key;
  std::string_view tray_label;
  std::string_view workspace_path;
};

struct DiscussionLocationResolution {
  std::optional<DiscussionLocation> location = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

[[nodiscard]] DiscussionLocationResolution resolve_discussion_location(
    DiscussionLocationInput const& input);

struct DiscussionTranscriptPageRequest {
  std::size_t from_index = 0U;
  std::size_t max_turns = DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS;
  std::size_t max_bytes = MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES;
};

struct DiscussionTranscriptPageTurn {
  DiscussionTurn turn;
  bool prose_truncated = false;
  bool stderr_truncated = false;
};

struct DiscussionTranscriptPage {
  DiscussionId discussion_id;
  std::size_t total_turns = 0U;
  std::size_t from_index = 0U;
  std::size_t next_index = 0U;
  bool has_more = false;
  std::vector<DiscussionTranscriptPageTurn> turns;
};

[[nodiscard]] DiscussionTranscriptPage slice_discussion_transcript(
    Discussion const& discussion, DiscussionTranscriptPageRequest const& request = {});

[[nodiscard]] std::string build_discussion_handoff_prompt(Discussion const& discussion);

struct DiscussionCreateOutcome {
  std::optional<DiscussionId> id = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

class DiscussionManager {
 public:
  [[nodiscard]] static DiscussionManager load(
      std::filesystem::path store_path,
      DiscussionProviderCommandConfig config = configured_discussion_provider_config(),
      DiscussionTimestamp now = current_discussion_timestamp());
  [[nodiscard]] static DiscussionManager load_or_recover(
      std::filesystem::path store_path,
      DiscussionProviderCommandConfig config = configured_discussion_provider_config(),
      DiscussionTimestamp now = current_discussion_timestamp());

  DiscussionManager(DiscussionManager const&) = delete;
  DiscussionManager& operator=(DiscussionManager const&) = delete;
  DiscussionManager(DiscussionManager&&) noexcept = default;
  DiscussionManager& operator=(DiscussionManager&&) noexcept = default;
  ~DiscussionManager() = default;

  [[nodiscard]] DiscussionCreateOutcome create_and_start(
      std::string topic, DiscussionLocation location, std::vector<AgentProvider> participants,
      DiscussionTimestamp now, std::optional<std::string> ledger_item_id = std::nullopt);

  [[nodiscard]] std::vector<DiscussionId> poll_completed_turns(DiscussionTimestamp now);

  [[nodiscard]] bool nudge(DiscussionId const& id, std::string message,
                           std::vector<std::string> const& answered_decision_ids,
                           DiscussionTimestamp now);
  [[nodiscard]] bool pause(DiscussionId const& id);
  [[nodiscard]] bool resume(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool cancel_active_turn(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool retry(DiscussionId const& id, DiscussionTimestamp now);
  [[nodiscard]] bool mark_seen(DiscussionId const& id, std::uint64_t summary_revision,
                               DiscussionTimestamp now);

  [[nodiscard]] AgentArchiveOutcome request_archive(DiscussionId const& id,
                                                    DiscussionTimestamp now);
  [[nodiscard]] bool resolve_archive_confirmation(bool confirmed, DiscussionTimestamp now);
  void cancel_archive_confirmation() noexcept { pending_archive_id.reset(); }
  [[nodiscard]] std::optional<DiscussionId> const& pending_archive_confirmation() const noexcept {
    return pending_archive_id;
  }

  [[nodiscard]] std::size_t archive_tray(std::string_view tray_key, DiscussionTimestamp now);
  [[nodiscard]] bool reopen_archived(DiscussionId const& id, DiscussionTimestamp now);

  [[nodiscard]] bool record_handoff(DiscussionId const& id, AgentProvider provider,
                                    std::string approved_prompt, AgentSessionId session_id,
                                    DiscussionTimestamp now);

  void set_open_discussion(std::optional<DiscussionId> id);
  [[nodiscard]] std::optional<DiscussionId> const& open_discussion_id() const noexcept {
    return open_id;
  }

  [[nodiscard]] Discussion const* find(DiscussionId const& id) const;
  [[nodiscard]] std::vector<Discussion const*> active_discussions() const;
  [[nodiscard]] std::vector<Discussion const*> archived_discussions() const;
  [[nodiscard]] std::vector<Discussion const*> all_discussions() const;

  [[nodiscard]] base::FileDescriptor notification_descriptor() const noexcept {
    return worker->notification_descriptor();
  }

  [[nodiscard]] std::optional<std::string> const& status_notice() const noexcept { return notice; }
  void set_status_notice(std::string text);
  void clear_status_notice() noexcept { notice.reset(); }

 private:
  DiscussionManager(DiscussionStore store_value, std::vector<Discussion> discussions_value,
                    DiscussionProviderCommandConfig config_value,
                    std::uint64_t next_sequence_value);

  [[nodiscard]] Discussion* find_mutable(DiscussionId const& id);
  [[nodiscard]] DiscussionId allocate_discussion_id();
  bool maybe_dispatch_next(Discussion& discussion, DiscussionTimestamp now);
  void persist();

  DiscussionStore store;
  std::vector<Discussion> discussions;
  DiscussionProviderCommandConfig provider_config;
  std::unique_ptr<DiscussionTurnWorker> worker;
  std::uint64_t next_sequence = 1U;
  std::optional<DiscussionId> open_id;
  std::optional<DiscussionId> pending_archive_id;
  std::optional<std::string> notice;
};

}  // namespace moe::parent
