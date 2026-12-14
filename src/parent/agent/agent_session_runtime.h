#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_provider_event_channel.h"
#include "src/parent/agent/agent_provider_event_router.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_navigator.h"
#include "src/parent/agent/agent_session_registry.h"
#include "src/parent/agent/agent_session_registry_store.h"
#include "src/parent/agent/osc_program_status_parser.h"

namespace moe::parent {

inline constexpr std::int64_t AGENT_IDLE_EXPIRY_MS =
    std::int64_t{14} * std::int64_t{24} * std::int64_t{60} * std::int64_t{60} * std::int64_t{1000};
inline constexpr std::int64_t AGENT_STALE_WORKING_MS =
    std::int64_t{6} * std::int64_t{60} * std::int64_t{60} * std::int64_t{1000};
inline constexpr std::int64_t AGENT_PROCESS_LAUNCH_GRACE_MS = std::int64_t{2000};

inline constexpr std::uint32_t DEFAULT_MAX_AGENT_SPAWN_DEPTH = 1U;
inline constexpr std::uint32_t HARD_MAX_AGENT_SPAWN_DEPTH = 4U;

[[nodiscard]] AgentProviderCommands configured_agent_provider_commands();
[[nodiscard]] std::uint32_t configured_max_agent_spawn_depth();
[[nodiscard]] AgentSessionTimestamp current_agent_timestamp();

struct AgentLaunchProvenance {
  std::optional<std::string> spawned_by = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::uint32_t spawn_depth = 0U;
};

struct AgentLaunchPlan {
  std::optional<AgentSessionId> session_id;
  std::vector<std::string> command;
  std::optional<std::filesystem::path> owned_prompt_file = std::nullopt;
  std::optional<std::string> error;
};

enum class AgentArchiveOutcome : std::uint8_t {
  NOT_FOUND,
  ARCHIVED,
  NEEDS_CONFIRMATION,
};

struct AgentArchiveResolution {
  bool archived = false;
  bool rejected = false;
  std::optional<AgentSessionLocation> location_to_interrupt;
};

struct AgentArchiveConfirmationInput {
  bool confirmed = false;
  std::optional<AgentSessionId> expected_id = std::nullopt;
  std::optional<std::uint64_t> expected_generation = std::nullopt;
};

struct AgentResumePlan {
  std::optional<AgentSessionId> session_id;
  std::optional<AgentSessionLocation> preferred_location;
  std::vector<std::string> command;
  std::optional<std::string> error;
};

class AgentSessionRuntime {
 public:
  [[nodiscard]] static AgentSessionRuntime load(
      std::filesystem::path store_path,
      AgentProviderCommands commands = configured_agent_provider_commands(),
      AgentSessionTimestamp now = current_agent_timestamp());
  [[nodiscard]] static AgentSessionRuntime load_or_recover(
      std::filesystem::path store_path,
      AgentProviderCommands commands = configured_agent_provider_commands(),
      AgentSessionTimestamp now = current_agent_timestamp());

  [[nodiscard]] AgentLaunchPlan prepare_launch(
      AgentProvider provider, AgentSessionLocation const& location, bool pane_prompt_ready,
      AgentProviderEventChannel const& channel, AgentSessionTimestamp now,
      std::optional<std::string> initial_prompt = std::nullopt,
      AgentLaunchProvenance provenance = {});
  [[nodiscard]] AgentSessionId register_cli_launch(AgentProvider provider,
                                                   AgentSessionLocation const& location,
                                                   AgentSessionTimestamp now);
  void rollback_launch(AgentSessionId const& id, bool allow_identified = false);

  [[nodiscard]] AgentProviderEventRouteResult handle_provider_event(
      std::string_view raw_message, AgentProviderEventRouteContext const& context);
  [[nodiscard]] bool handle_program_status(std::string_view tray_key, PaneId pane_id,
                                           OscProgramStatusEvent const& event, bool pane_visible,
                                           AgentSessionTimestamp now);

  [[nodiscard]] std::size_t report_visible_panes(std::string_view tray_key,
                                                 std::span<PaneId const> pane_ids,
                                                 AgentSessionTimestamp now);
  [[nodiscard]] bool acknowledge_focused_pane(std::string_view tray_key, PaneId pane_id,
                                              AgentSessionTimestamp now);
  void record_pane_activity(std::string_view tray_key, PaneId pane_id, AgentSessionTimestamp now);

  [[nodiscard]] std::optional<AgentSession> quick_jump(std::string_view current_tray_key,
                                                       PaneId current_pane_id);

  bool toggle_side_pane() noexcept;
  void set_side_pane_open(bool open) noexcept;
  [[nodiscard]] bool side_pane_open() const noexcept { return side_pane_visible; }

  [[nodiscard]] bool toggle_priority(AgentSessionId const& id);
  [[nodiscard]] bool move_priority(AgentSessionId const& id, AgentPriorityDirection direction);

  [[nodiscard]] AgentArchiveOutcome request_archive(AgentSessionId const& id,
                                                    AgentSessionTimestamp now);
  [[nodiscard]] AgentArchiveResolution resolve_archive_confirmation(
      AgentArchiveConfirmationInput const& input, AgentSessionTimestamp now);
  void cancel_archive_confirmation() noexcept;
  [[nodiscard]] std::optional<AgentSessionId> const& pending_archive_confirmation() const noexcept {
    return pending_archive_id;
  }
  [[nodiscard]] std::optional<std::uint64_t> pending_archive_confirmation_generation()
      const noexcept {
    return pending_archive_id.has_value() ? std::optional<std::uint64_t>(pending_archive_generation)
                                          : std::nullopt;
  }

  [[nodiscard]] std::size_t archive_tray(std::string_view tray_key, AgentSessionTimestamp now);
  [[nodiscard]] bool reconcile_pane_returned_to_prompt(std::string_view tray_key, PaneId pane_id,
                                                       AgentSessionTimestamp now);
  [[nodiscard]] std::size_t reconcile_missing_panes(
      std::function<bool(std::string_view tray_key)> const& tray_exists,
      std::function<bool(std::string_view tray_key, PaneId pane_id)> const& pane_exists,
      AgentSessionTimestamp now);
  [[nodiscard]] std::size_t reconcile_exited_pane_processes(
      std::function<bool(std::string_view tray_key, PaneId pane_id)> const&
          pane_has_foreground_process,
      AgentSessionTimestamp now, std::int64_t launch_grace_ms = AGENT_PROCESS_LAUNCH_GRACE_MS);
  [[nodiscard]] std::size_t run_periodic_maintenance(AgentSessionTimestamp now);
  [[nodiscard]] std::size_t update_tray_labels(
      std::function<std::string(std::string_view tray_key)> const& label_for_tray_key);

  [[nodiscard]] AgentResumePlan prepare_resume(AgentSessionId const& id,
                                               AgentSessionLocation const& target_location,
                                               AgentProviderEventChannel const& channel);
  [[nodiscard]] bool commit_resume(AgentSessionId const& id,
                                   AgentSessionLocation const& target_location,
                                   AgentSessionTimestamp now);
  void mark_resume_failure(AgentSessionId const& id, AgentResumeFailureReason reason,
                           std::string notice_text);

  [[nodiscard]] AgentSession const* find(AgentSessionId const& id) const;
  [[nodiscard]] AgentSession const* find_active_for_pane(std::string_view tray_key,
                                                         PaneId pane_id) const;
  [[nodiscard]] std::vector<AgentSession const*> ordered_active_sessions() const;
  [[nodiscard]] std::vector<AgentSession const*> ordered_active_sessions_by_recency() const;
  [[nodiscard]] std::vector<AgentSession const*> ordered_archived_sessions() const;
  [[nodiscard]] std::optional<std::size_t> priority_rank(AgentSessionId const& id) const;
  [[nodiscard]] AgentAttentionCounts attention_counts() const;

  [[nodiscard]] std::optional<std::string> const& status_notice() const noexcept { return notice; }
  [[nodiscard]] std::chrono::steady_clock::time_point status_notice_updated_at() const noexcept {
    return notice_updated_at;
  }
  void set_status_notice(std::string text);
  void clear_status_notice() noexcept;
  void record_historical_session_id_floor(AgentSessionId const& id);

 private:
  AgentSessionRuntime(AgentSessionRegistryStore store_value, AgentSessionRegistry registry_value,
                      AgentProviderCommands commands_value, std::uint64_t next_sequence_value);

  [[nodiscard]] AgentSessionId allocate_session_id();
  void clear_pending_archive_if_not_working() noexcept;
  void persist();
  void persist_best_effort(std::string_view context);

  AgentSessionRegistryStore store;
  AgentSessionRegistry registry;
  AgentSessionNavigator navigator;
  AgentProviderCommands provider_commands;
  std::uint64_t next_session_sequence = 1U;
  std::uint64_t next_archive_generation = 1U;
  bool side_pane_visible = true;
  std::optional<AgentSessionId> pending_archive_id;
  std::uint64_t pending_archive_generation = 0U;
  std::optional<std::string> notice;
  std::chrono::steady_clock::time_point notice_updated_at;
};

}  // namespace moe::parent
