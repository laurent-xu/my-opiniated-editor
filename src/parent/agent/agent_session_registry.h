#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session.h"

namespace moe::parent {

class AgentSessionRegistry {
 public:
  [[nodiscard]] static AgentSessionRegistry from_snapshot(
      AgentSessionRegistrySnapshot const& snapshot);

  void add(AgentSessionRegistration const& registration, AgentSessionTimestamp now);

  [[nodiscard]] AgentSession const* find(AgentSessionId const& id) const;
  [[nodiscard]] AgentSession const* find(AgentProvider provider,
                                         ProviderSessionId const& provider_session_id) const;
  [[nodiscard]] AgentSession const* find_active_for_pane(std::string_view tray_key,
                                                         PaneId pane_id) const;

  [[nodiscard]] bool attach_provider_session_id(AgentSessionId const& id,
                                                ProviderSessionId const& provider_session_id);
  [[nodiscard]] bool update_prompt_snippet(AgentSessionId const& id, std::string_view raw_prompt);
  [[nodiscard]] bool relocate(AgentSessionId const& id, AgentSessionLocation const& location);
  [[nodiscard]] std::size_t update_tray_labels(
      std::function<std::string(std::string_view tray_key)> const& label_for_tray_key);
  [[nodiscard]] bool discard_unidentified_launch(AgentSessionId const& id);
  [[nodiscard]] bool discard_launch(AgentSessionId const& id, bool allow_identified = false);

  [[nodiscard]] bool turn_started(AgentSessionId const& id, AgentSessionTimestamp now);
  [[nodiscard]] bool input_required(AgentSessionId const& id, AgentNeedsActionReason reason,
                                    AgentSessionTimestamp now);
  [[nodiscard]] bool input_resolved(AgentSessionId const& id, AgentSessionTimestamp now);
  [[nodiscard]] bool turn_completed(AgentSessionId const& id, bool pane_visible,
                                    AgentSessionTimestamp now);
  [[nodiscard]] bool mark_visible(AgentSessionId const& id, AgentSessionTimestamp now);
  [[nodiscard]] std::size_t mark_visible_panes(std::string_view tray_key,
                                               std::span<PaneId const> pane_ids,
                                               AgentSessionTimestamp now);
  [[nodiscard]] bool record_activity(AgentSessionId const& id, AgentSessionTimestamp now);

  [[nodiscard]] bool archive(AgentSessionId const& id, AgentArchiveReason reason,
                             AgentSessionTimestamp now);
  [[nodiscard]] bool mark_closed(AgentSessionId const& id, AgentSessionTimestamp now);
  [[nodiscard]] bool mark_resume_failure(AgentSessionId const& id, AgentResumeFailureReason reason);
  [[nodiscard]] std::size_t archive_tray_sessions(std::string_view tray_key,
                                                  AgentSessionTimestamp now);
  [[nodiscard]] bool resume(AgentSessionId const& id, AgentSessionTimestamp now);
  [[nodiscard]] std::size_t archive_idle_sessions(AgentIdleExpiry const& expiry);
  [[nodiscard]] std::size_t reconcile_after_restart(AgentSessionTimestamp now);
  [[nodiscard]] std::size_t mark_stale_working_sessions(AgentStaleWorkingCheck const& check);

  [[nodiscard]] bool toggle_priority(AgentSessionId const& id);
  [[nodiscard]] bool move_priority(AgentSessionId const& id, AgentPriorityDirection direction);
  [[nodiscard]] std::optional<std::size_t> priority_rank(AgentSessionId const& id) const;

  [[nodiscard]] std::vector<AgentSession const*> ordered_active_sessions() const;
  [[nodiscard]] std::vector<AgentSession const*> ordered_active_sessions_by_recency() const;
  [[nodiscard]] std::vector<AgentSession const*> ordered_archived_sessions() const;
  [[nodiscard]] AgentAttentionCounts attention_counts() const;
  [[nodiscard]] std::uint64_t next_session_sequence() const noexcept {
    return next_session_sequence_value;
  }
  void advance_next_session_sequence(std::uint64_t min_next) noexcept;
  [[nodiscard]] AgentSessionRegistrySnapshot snapshot() const;

 private:
  [[nodiscard]] AgentSession* mutable_session(AgentSessionId const& id);
  static void enter_active_state(AgentSession& session, AgentSessionState state,
                                 AgentSessionTimestamp now, bool update_activity);
  void remove_priority(AgentSessionId const& id);

  std::map<AgentSessionId, AgentSession> sessions;
  std::vector<AgentSessionId> priorities;
  std::uint64_t next_session_sequence_value = 1U;
};

}  // namespace moe::parent
