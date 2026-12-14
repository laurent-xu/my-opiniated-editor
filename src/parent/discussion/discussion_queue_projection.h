#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_picker_model.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_manager.h"

namespace moe::parent {

enum class QueueItemKind : std::uint8_t {
  AGENT_SESSION,
  DISCUSSION,
};

struct QueueItemKey {
  QueueItemKind kind = QueueItemKind::AGENT_SESSION;
  std::string id;

  [[nodiscard]] friend bool operator==(QueueItemKey const& lhs, QueueItemKey const& rhs) = default;
};

struct QueuePaneTarget {
  AgentSessionId session_id;
  std::string tray_key;
  PaneId pane_id;

  [[nodiscard]] friend bool operator==(QueuePaneTarget const& lhs,
                                       QueuePaneTarget const& rhs) = default;
};

struct QueueDiscussionTarget {
  DiscussionId discussion_id;

  [[nodiscard]] friend bool operator==(QueueDiscussionTarget const& lhs,
                                       QueueDiscussionTarget const& rhs) = default;
};

using QueueItemTarget = std::variant<QueuePaneTarget, QueueDiscussionTarget>;

struct ProjectedQueueRow {
  QueueItemKind kind = QueueItemKind::AGENT_SESSION;
  std::string id;
  AgentSessionState state = AgentSessionState::SEEN_IDLE;
  std::optional<std::size_t> priority_rank = std::nullopt;
  std::int64_t state_entered_at_ms = 0;
  std::int64_t last_activity_at_ms = 0;
  AgentSession const* agent_session = nullptr;
  Discussion const* discussion = nullptr;
  QueueItemTarget target;
};

class UnifiedQueueCoordinator {
 public:
  void sync_from_sources(AgentSessionRuntime const& agents, DiscussionManager const& discussions);
  void restore_persisted_priority_order(std::vector<std::string> const& persisted_entries,
                                        AgentSessionRuntime const& agents,
                                        DiscussionManager const& discussions);
  [[nodiscard]] std::vector<std::string> export_priority_order() const;

  [[nodiscard]] std::optional<std::size_t> priority_rank(QueueItemKey const& key) const;

  [[nodiscard]] bool toggle_priority(QueueItemKey const& key, AgentSessionRuntime& agents,
                                     DiscussionManager& discussions);
  [[nodiscard]] bool move_priority(QueueItemKey const& key, AgentPriorityDirection direction,
                                   AgentSessionRuntime& agents, DiscussionManager& discussions);

  [[nodiscard]] std::vector<ProjectedQueueRow> project_active_queue(
      AgentSessionRuntime const& agents, DiscussionManager const& discussions) const;

  [[nodiscard]] static AgentAttentionCounts compute_attention_counts(
      AgentSessionRuntime const& agents, DiscussionManager const& discussions);

  [[nodiscard]] std::optional<QueueItemTarget> quick_jump_next(
      AgentSessionRuntime const& agents, DiscussionManager const& discussions,
      std::optional<QueueItemKey> const& current_item);

  [[nodiscard]] std::vector<AgentSessionPickerRow> build_unified_picker_rows(
      AgentSessionRuntime const& agents, DiscussionManager const& discussions, AgentPickerView view,
      std::int64_t now_ms) const;

  void invalidate_navigation() noexcept;

 private:
  [[nodiscard]] std::vector<QueueItemKey> effective_priority_order(
      AgentSessionRuntime const& agents, DiscussionManager const& discussions) const;
  struct CycleEntry {
    QueueItemKey key;
    AgentSessionState state = AgentSessionState::SEEN_IDLE;
    std::int64_t state_entered_at_ms = 0;
    std::optional<std::size_t> priority_rank = std::nullopt;
    bool visited_in_cycle = false;
    bool acknowledged_during_cycle = false;

    [[nodiscard]] friend bool operator==(CycleEntry const& lhs, CycleEntry const& rhs) = default;
  };

  std::vector<QueueItemKey> priority_order;
  std::vector<CycleEntry> nav_cycle;
  std::size_t nav_next_index = 0U;
  bool nav_cycle_wrapped = false;
};

}  // namespace moe::parent
