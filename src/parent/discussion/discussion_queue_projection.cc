#include "src/parent/discussion/discussion_queue_projection.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/parent/agent/agent_session_id.h"
#include "src/parent/discussion/discussion_id.h"

namespace moe::parent {
namespace {

int state_sort_bucket(AgentSessionState const state) noexcept {
  switch (state) {
    case AgentSessionState::NEEDS_ACTION:
      return 0;
    case AgentSessionState::UNREAD_FINISHED:
      return 1;
    case AgentSessionState::WORKING:
      return 2;
    case AgentSessionState::SEEN_IDLE:
      return 3;
    case AgentSessionState::CLOSED:
      return 4;
    case AgentSessionState::ARCHIVED:
      return 5;
  }
  return 6;
}

bool state_uses_fifo(AgentSessionState const state) noexcept {
  return state == AgentSessionState::NEEDS_ACTION || state == AgentSessionState::UNREAD_FINISHED ||
         state == AgentSessionState::WORKING;
}

bool is_priority_eligible(AgentSessionState const state) noexcept {
  return state != AgentSessionState::ARCHIVED && state != AgentSessionState::CLOSED;
}

bool is_quick_jump_eligible(AgentSessionState const state) noexcept {
  return state == AgentSessionState::NEEDS_ACTION || state == AgentSessionState::UNREAD_FINISHED ||
         state == AgentSessionState::SEEN_IDLE || state == AgentSessionState::WORKING;
}

std::string pad_right(std::string_view const text, std::size_t const width) {
  std::string out(text);
  if (out.size() < width) {
    out.append(width - out.size(), ' ');
  }
  return out;
}

std::string format_discussion_picker_line(Discussion const& discussion,
                                          std::optional<std::size_t> const rank,
                                          AgentPickerView const view, std::int64_t const now_ms) {
  std::string priority_col;
  if (view == AgentPickerView::RECENT && rank.has_value()) {
    priority_col = "P" + std::to_string(*rank);
  }

  std::string line;
  line.append(pad_right(priority_col, 4U));
  line.append(pad_right(agent_state_label(discussion.state), 10U));
  line.append(pad_right("Discuss", 8U));
  line.append(pad_right(discussion.location.tray_label, 18U));
  line.append(pad_right(discussion_resolution_status_label(discussion.resolution_status), 16U));
  line.append(pad_right(
      format_agent_relative_age_ms(now_ms - discussion.last_activity_at.milliseconds_since_epoch()),
      5U));
  line.append(discussion.topic);
  if (!discussion.location.workspace_path.empty()) {
    line.append("  ");
    line.append(discussion.location.workspace_path.string());
  }
  return line;
}

std::string format_agent_picker_line(AgentSession const& session,
                                     std::optional<std::size_t> const rank,
                                     AgentPickerView const view, std::int64_t const now_ms) {
  std::string priority_col;
  if (view == AgentPickerView::RECENT && rank.has_value()) {
    priority_col = "P" + std::to_string(*rank);
  }

  std::string line;
  line.append(pad_right(priority_col, 4U));
  line.append(pad_right(agent_state_label(session.state), 10U));
  line.append(pad_right(agent_provider_display_name(session.provider), 8U));
  line.append(pad_right(session.location.tray_label, 18U));
  line.append("pane ");
  line.append(pad_right(std::to_string(session.location.pane_id.value()), 4U));
  line.append(pad_right(
      format_agent_relative_age_ms(now_ms - session.last_activity_at.milliseconds_since_epoch()),
      5U));

  if (session.needs_action_reason.has_value()) {
    line.append(agent_needs_action_reason_label(*session.needs_action_reason));
  } else if (session.state == AgentSessionState::ARCHIVED) {
    line.append("Archived");
  }
  if (session.prompt_snippet.has_value()) {
    line.append("  ");
    line.append(*session.prompt_snippet);
  }
  if (session.provider_session_id.has_value()) {
    line.append("  [");
    line.append(session.provider_session_id->value());
    line.push_back(']');
  }
  if (!session.location.workspace_path.empty()) {
    line.append("  ");
    line.append(session.location.workspace_path.string());
  }
  return line;
}

}  // namespace

std::vector<QueueItemKey> UnifiedQueueCoordinator::effective_priority_order(
    AgentSessionRuntime const& agents, DiscussionManager const& discussions) const {
  std::vector<QueueItemKey> effective = priority_order;
  std::erase_if(effective, [&](QueueItemKey const& key) {
    if (key.kind == QueueItemKind::AGENT_SESSION) {
      // R12-H5: Defensively ignore malformed identifiers instead of throwing std::invalid_argument.
      if (!is_valid_agent_identifier(key.id)) {
        return true;
      }
      AgentSession const* const session = agents.find(AgentSessionId(key.id));
      if (session == nullptr || !is_priority_eligible(session->state)) {
        return true;
      }
      return !agents.priority_rank(session->id).has_value();
    }
    if (!is_valid_discussion_identifier(key.id)) {
      return true;
    }
    Discussion const* const discussion = discussions.find(DiscussionId(key.id));
    return discussion == nullptr || !is_priority_eligible(discussion->state);
  });

  // R13-L1: Append any missing prioritized agents BEFORE reconciling agent-relative slots so a
  // single restoration pass is strictly idempotent even when both membership and relative agent
  // ordering diverge (e.g., persisted [disc, A] vs authoritative registry [B, A] -> [disc, B, A]).
  std::vector<std::pair<std::size_t, AgentSessionId>> missing_agents;
  for (AgentSession const* const session : agents.ordered_active_sessions()) {
    if (!is_priority_eligible(session->state)) {
      continue;
    }
    std::optional<std::size_t> const rank = agents.priority_rank(session->id);
    if (!rank.has_value()) {
      continue;
    }
    QueueItemKey const key{.kind = QueueItemKind::AGENT_SESSION, .id = session->id.value()};
    if (std::ranges::find(effective, key) == effective.end()) {
      missing_agents.emplace_back(*rank, session->id);
    }
  }
  std::ranges::sort(missing_agents,
                    [](auto const& lhs, auto const& rhs) { return lhs.first < rhs.first; });
  for (auto const& [rank, id] : missing_agents) {
    static_cast<void>(rank);
    effective.push_back(QueueItemKey{.kind = QueueItemKind::AGENT_SESSION, .id = id.value()});
  }

  // R12-M3 + R13-L1: AgentSessionRuntime is authoritative for relative agent-to-agent priority
  // order. Reconcile ALL agent slots in-place (including newly appended missing agents) so
  // discussions keep their interleaved positions while agent-relative order always matches the
  // authoritative agent registry on the very first reconciliation.
  std::vector<std::size_t> agent_slot_indices;
  std::vector<std::pair<std::size_t, QueueItemKey>> all_agents;
  for (std::size_t idx = 0U; idx < effective.size(); ++idx) {
    if (effective[idx].kind != QueueItemKind::AGENT_SESSION) {
      continue;
    }
    std::optional<std::size_t> const rank = agents.priority_rank(AgentSessionId(effective[idx].id));
    if (!rank.has_value()) {
      continue;
    }
    agent_slot_indices.push_back(idx);
    all_agents.emplace_back(*rank, effective[idx]);
  }
  std::ranges::sort(all_agents,
                    [](auto const& lhs, auto const& rhs) { return lhs.first < rhs.first; });
  for (std::size_t slot = 0U; slot < agent_slot_indices.size(); ++slot) {
    effective[agent_slot_indices[slot]] = std::move(all_agents[slot].second);
  }
  return effective;
}

void UnifiedQueueCoordinator::sync_from_sources(AgentSessionRuntime const& agents,
                                                DiscussionManager const& discussions) {
  priority_order = effective_priority_order(agents, discussions);
}

void UnifiedQueueCoordinator::restore_persisted_priority_order(
    std::vector<std::string> const& persisted_entries, AgentSessionRuntime const& agents,
    DiscussionManager const& discussions) {
  constexpr std::string_view DISC_PREFIX = "disc:";
  constexpr std::string_view AGENT_PREFIX = "agent:";
  priority_order.clear();
  priority_order.reserve(persisted_entries.size());
  for (std::string const& entry : persisted_entries) {
    QueueItemKey key;
    if (entry.starts_with(DISC_PREFIX)) {
      std::string_view const raw_id = std::string_view(entry).substr(DISC_PREFIX.size());
      if (!is_valid_discussion_identifier(raw_id)) {
        continue;
      }
      key = QueueItemKey{.kind = QueueItemKind::DISCUSSION, .id = std::string(raw_id)};
    } else if (entry.starts_with(AGENT_PREFIX)) {
      std::string_view const raw_id = std::string_view(entry).substr(AGENT_PREFIX.size());
      if (!is_valid_agent_identifier(raw_id)) {
        continue;
      }
      key = QueueItemKey{.kind = QueueItemKind::AGENT_SESSION, .id = std::string(raw_id)};
    } else {
      continue;
    }
    if (std::ranges::find(priority_order, key) == priority_order.end()) {
      priority_order.push_back(std::move(key));
    }
  }
  sync_from_sources(agents, discussions);
  invalidate_navigation();
}

std::vector<std::string> UnifiedQueueCoordinator::export_priority_order() const {
  std::vector<std::string> out;
  out.reserve(priority_order.size());
  for (QueueItemKey const& key : priority_order) {
    if (key.id.empty()) {
      continue;
    }
    out.push_back((key.kind == QueueItemKind::DISCUSSION ? "disc:" : "agent:") + key.id);
  }
  return out;
}

std::optional<std::size_t> UnifiedQueueCoordinator::priority_rank(QueueItemKey const& key) const {
  auto const it = std::ranges::find(priority_order, key);
  if (it == priority_order.end()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(std::distance(priority_order.begin(), it)) + 1U;
}

bool UnifiedQueueCoordinator::toggle_priority(QueueItemKey const& key, AgentSessionRuntime& agents,
                                              DiscussionManager& discussions) {
  sync_from_sources(agents, discussions);

  if (key.kind == QueueItemKind::AGENT_SESSION) {
    if (!is_valid_agent_identifier(key.id)) {
      return false;
    }
    if (!agents.toggle_priority(AgentSessionId(key.id))) {
      return false;
    }
    auto const it = std::ranges::find(priority_order, key);
    if (it != priority_order.end()) {
      priority_order.erase(it);
    } else {
      priority_order.push_back(key);
    }
    discussions.update_persisted_priority_order(export_priority_order());
    invalidate_navigation();
    return true;
  }

  if (!is_valid_discussion_identifier(key.id)) {
    return false;
  }
  Discussion const* const discussion = discussions.find(DiscussionId(key.id));
  if (discussion == nullptr || !is_priority_eligible(discussion->state)) {
    return false;
  }
  auto const it = std::ranges::find(priority_order, key);
  if (it != priority_order.end()) {
    priority_order.erase(it);
  } else {
    priority_order.push_back(key);
  }
  discussions.update_persisted_priority_order(export_priority_order());
  invalidate_navigation();
  return true;
}

bool UnifiedQueueCoordinator::move_priority(QueueItemKey const& key,
                                            AgentPriorityDirection const direction,
                                            AgentSessionRuntime& agents,
                                            DiscussionManager& discussions) {
  sync_from_sources(agents, discussions);
  auto const it = std::ranges::find(priority_order, key);
  if (it == priority_order.end()) {
    return false;
  }
  auto const index = static_cast<std::size_t>(std::distance(priority_order.begin(), it));
  if (direction == AgentPriorityDirection::UP && index == 0U) {
    return false;
  }
  if (direction == AgentPriorityDirection::DOWN && index + 1U >= priority_order.size()) {
    return false;
  }
  std::size_t const swap_index =
      direction == AgentPriorityDirection::UP ? (index - 1U) : (index + 1U);

  bool const both_agents = priority_order[index].kind == QueueItemKind::AGENT_SESSION &&
                           priority_order[swap_index].kind == QueueItemKind::AGENT_SESSION;
  std::swap(priority_order[index], priority_order[swap_index]);
  if (both_agents) {
    static_cast<void>(agents.move_priority(AgentSessionId(key.id), direction));
  }
  discussions.update_persisted_priority_order(export_priority_order());
  invalidate_navigation();
  return true;
}

std::vector<ProjectedQueueRow> UnifiedQueueCoordinator::project_active_queue(
    AgentSessionRuntime const& agents, DiscussionManager const& discussions) const {
  std::vector<QueueItemKey> const effective_order = effective_priority_order(agents, discussions);
  auto rank_for = [&effective_order](QueueItemKey const& key) -> std::optional<std::size_t> {
    auto const it = std::ranges::find(effective_order, key);
    if (it == effective_order.end()) {
      return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(effective_order.begin(), it)) + 1U;
  };

  std::vector<ProjectedQueueRow> rows;
  std::vector<AgentSession const*> const active_agents = agents.ordered_active_sessions();
  std::vector<Discussion const*> const active_discussions = discussions.active_discussions();
  rows.reserve(active_agents.size() + active_discussions.size());

  for (AgentSession const* const session : active_agents) {
    QueueItemKey const key{.kind = QueueItemKind::AGENT_SESSION, .id = session->id.value()};
    rows.push_back(ProjectedQueueRow{
        .kind = QueueItemKind::AGENT_SESSION,
        .id = session->id.value(),
        .state = session->state,
        .priority_rank = rank_for(key),
        .state_entered_at_ms = session->state_entered_at.milliseconds_since_epoch(),
        .last_activity_at_ms = session->last_activity_at.milliseconds_since_epoch(),
        .agent_session = session,
        .discussion = nullptr,
        .target =
            QueuePaneTarget{
                .session_id = session->id,
                .tray_key = session->location.tray_key,
                .pane_id = session->location.pane_id,
            },
    });
  }

  for (Discussion const* const discussion : active_discussions) {
    QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = discussion->id.value()};
    rows.push_back(ProjectedQueueRow{
        .kind = QueueItemKind::DISCUSSION,
        .id = discussion->id.value(),
        .state = discussion->state,
        .priority_rank = rank_for(key),
        .state_entered_at_ms = discussion->state_entered_at.milliseconds_since_epoch(),
        .last_activity_at_ms = discussion->last_activity_at.milliseconds_since_epoch(),
        .agent_session = nullptr,
        .discussion = discussion,
        .target =
            QueueDiscussionTarget{
                .discussion_id = discussion->id,
            },
    });
  }

  std::ranges::sort(rows, [](ProjectedQueueRow const& lhs, ProjectedQueueRow const& rhs) {
    int const lhs_bucket = state_sort_bucket(lhs.state);
    int const rhs_bucket = state_sort_bucket(rhs.state);
    if (lhs_bucket != rhs_bucket) {
      return lhs_bucket < rhs_bucket;
    }
    if (lhs.priority_rank.has_value() != rhs.priority_rank.has_value()) {
      return lhs.priority_rank.has_value();
    }
    if (lhs.priority_rank.has_value() && rhs.priority_rank.has_value() &&
        *lhs.priority_rank != *rhs.priority_rank) {
      return *lhs.priority_rank < *rhs.priority_rank;
    }
    if (lhs.state_entered_at_ms != rhs.state_entered_at_ms) {
      return state_uses_fifo(lhs.state) ? (lhs.state_entered_at_ms < rhs.state_entered_at_ms)
                                        : (lhs.state_entered_at_ms > rhs.state_entered_at_ms);
    }
    if (lhs.kind != rhs.kind) {
      return lhs.kind == QueueItemKind::AGENT_SESSION;
    }
    return lhs.id < rhs.id;
  });

  return rows;
}

AgentAttentionCounts UnifiedQueueCoordinator::compute_attention_counts(
    AgentSessionRuntime const& agents, DiscussionManager const& discussions) {
  AgentAttentionCounts counts = agents.attention_counts();
  for (Discussion const* const discussion : discussions.active_discussions()) {
    switch (discussion->state) {
      case AgentSessionState::NEEDS_ACTION:
        ++counts.agents;
        ++counts.action;
        break;
      case AgentSessionState::UNREAD_FINISHED:
        ++counts.agents;
        ++counts.unread;
        break;
      case AgentSessionState::WORKING:
        ++counts.agents;
        ++counts.working;
        break;
      case AgentSessionState::SEEN_IDLE:
        ++counts.agents;
        break;
      case AgentSessionState::CLOSED:
      case AgentSessionState::ARCHIVED:
        break;
    }
  }
  return counts;
}

std::optional<QueueItemTarget> UnifiedQueueCoordinator::quick_jump_next(
    AgentSessionRuntime const& agents, DiscussionManager const& discussions,
    std::optional<QueueItemKey> const& current_item) {
  std::vector<ProjectedQueueRow> const rows = project_active_queue(agents, discussions);

  std::vector<CycleEntry> desired_cycle;
  std::vector<CycleEntry> working_cycle;
  std::vector<std::pair<QueueItemKey, ProjectedQueueRow const*>> eligible_rows;
  eligible_rows.reserve(rows.size());

  for (ProjectedQueueRow const& row : rows) {
    if (!is_quick_jump_eligible(row.state)) {
      continue;
    }
    QueueItemKey const key{.kind = row.kind, .id = row.id};
    eligible_rows.emplace_back(key, &row);
    CycleEntry entry{
        .key = key,
        .state = row.state,
        .state_entered_at_ms = row.state_entered_at_ms,
        .priority_rank = row.priority_rank,
        .visited_in_cycle = false,
        .acknowledged_during_cycle = false,
    };
    if (row.state == AgentSessionState::WORKING) {
      working_cycle.push_back(std::move(entry));
    } else {
      desired_cycle.push_back(std::move(entry));
    }
  }
  desired_cycle.insert(desired_cycle.end(), working_cycle.begin(), working_cycle.end());

  auto find_live_row = [&eligible_rows](QueueItemKey const& key) -> ProjectedQueueRow const* {
    auto const it = std::ranges::find_if(eligible_rows,
                                         [&key](auto const& entry) { return entry.first == key; });
    return it == eligible_rows.end() ? nullptr : it->second;
  };

  bool cycle_compatible =
      !nav_cycle_wrapped && !nav_cycle.empty() && nav_cycle.size() == eligible_rows.size();
  if (cycle_compatible) {
    for (CycleEntry& recorded : nav_cycle) {
      ProjectedQueueRow const* const live = find_live_row(recorded.key);
      if (live == nullptr || live->priority_rank != recorded.priority_rank) {
        cycle_compatible = false;
        break;
      }
      if (recorded.state == AgentSessionState::UNREAD_FINISHED) {
        bool const visited_or_current = recorded.visited_in_cycle ||
                                        (current_item.has_value() && recorded.key == *current_item);
        if (live->state == AgentSessionState::SEEN_IDLE && visited_or_current) {
          recorded.visited_in_cycle = true;
          recorded.acknowledged_during_cycle = true;
          continue;
        }
        if (live->state == AgentSessionState::UNREAD_FINISHED &&
            !recorded.acknowledged_during_cycle &&
            live->state_entered_at_ms == recorded.state_entered_at_ms) {
          continue;
        }
        cycle_compatible = false;
        break;
      }
      if (live->state != recorded.state ||
          live->state_entered_at_ms != recorded.state_entered_at_ms) {
        cycle_compatible = false;
        break;
      }
    }
  }

  if (!cycle_compatible) {
    nav_cycle = std::move(desired_cycle);
    nav_next_index = 0U;
    nav_cycle_wrapped = false;
  }
  if (nav_cycle.empty()) {
    return std::nullopt;
  }

  if (current_item.has_value()) {
    for (CycleEntry& entry : nav_cycle) {
      if (entry.key == *current_item) {
        entry.visited_in_cycle = true;
      }
    }
  }

  std::size_t const total = nav_cycle.size();
  for (std::size_t step = 0U; step < total; ++step) {
    std::size_t const index = (nav_next_index + step) % total;
    QueueItemKey const& candidate_key = nav_cycle[index].key;
    if (current_item.has_value() && candidate_key == *current_item) {
      continue;
    }
    ProjectedQueueRow const* const live = find_live_row(candidate_key);
    if (live == nullptr) {
      continue;
    }
    nav_cycle[index].visited_in_cycle = true;
    if (index + 1U >= total) {
      nav_next_index = 0U;
      nav_cycle_wrapped = true;
    } else {
      nav_next_index = index + 1U;
    }
    return live->target;
  }
  return std::nullopt;
}

std::vector<AgentSessionPickerRow> UnifiedQueueCoordinator::build_unified_picker_rows(
    AgentSessionRuntime const& agents, DiscussionManager const& discussions,
    AgentPickerView const view, std::int64_t const now_ms) const {
  if (view == AgentPickerView::RECENT) {
    // Product contract (agent-session-queue.md): Recent picker shows active agents and
    // discussions in exact queue order (category -> priority rank -> entry time -> id).
    std::vector<ProjectedQueueRow> const projected = project_active_queue(agents, discussions);
    std::vector<AgentSessionPickerRow> out;
    out.reserve(projected.size());
    for (ProjectedQueueRow const& row : projected) {
      if (row.kind == QueueItemKind::AGENT_SESSION && row.agent_session != nullptr) {
        out.push_back(AgentSessionPickerRow{
            .id = row.agent_session->id,
            .display_line =
                format_agent_picker_line(*row.agent_session, row.priority_rank, view, now_ms),
            .discussion_id = std::nullopt,
        });
      } else if (row.kind == QueueItemKind::DISCUSSION && row.discussion != nullptr) {
        out.push_back(AgentSessionPickerRow{
            .id = std::nullopt,
            .display_line =
                format_discussion_picker_line(*row.discussion, row.priority_rank, view, now_ms),
            .discussion_id = row.discussion->id.value(),
        });
      }
    }
    return out;
  }

  std::vector<QueueItemKey> const effective_order = effective_priority_order(agents, discussions);
  auto rank_for = [&effective_order](QueueItemKey const& key) -> std::optional<std::size_t> {
    auto const it = std::ranges::find(effective_order, key);
    if (it == effective_order.end()) {
      return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(effective_order.begin(), it)) + 1U;
  };

  struct Candidate {
    AgentSessionPickerRow row;
    std::int64_t primary_ts = 0;
    std::int64_t secondary_ts = 0;
    std::string tie_id;
  };

  std::vector<Candidate> candidates;
  std::vector<AgentSession const*> const agent_list = agents.ordered_archived_sessions();
  std::vector<Discussion const*> const disc_list = discussions.archived_discussions();
  candidates.reserve(agent_list.size() + disc_list.size());

  for (AgentSession const* const session : agent_list) {
    QueueItemKey const key{.kind = QueueItemKind::AGENT_SESSION, .id = session->id.value()};
    std::int64_t const last_ms = session->last_activity_at.milliseconds_since_epoch();
    std::int64_t const entered_ms = session->state_entered_at.milliseconds_since_epoch();
    candidates.push_back(Candidate{
        .row =
            AgentSessionPickerRow{
                .id = session->id,
                .display_line = format_agent_picker_line(*session, rank_for(key), view, now_ms),
                .discussion_id = std::nullopt,
            },
        .primary_ts = entered_ms,
        .secondary_ts = last_ms,
        .tie_id = session->id.value(),
    });
  }

  for (Discussion const* const discussion : disc_list) {
    QueueItemKey const key{.kind = QueueItemKind::DISCUSSION, .id = discussion->id.value()};
    std::int64_t const last_ms = discussion->last_activity_at.milliseconds_since_epoch();
    std::int64_t const entered_ms = discussion->state_entered_at.milliseconds_since_epoch();
    candidates.push_back(Candidate{
        .row =
            AgentSessionPickerRow{
                .id = std::nullopt,
                .display_line =
                    format_discussion_picker_line(*discussion, rank_for(key), view, now_ms),
                .discussion_id = discussion->id.value(),
            },
        .primary_ts = entered_ms,
        .secondary_ts = last_ms,
        .tie_id = discussion->id.value(),
    });
  }

  std::ranges::sort(candidates, [](Candidate const& lhs, Candidate const& rhs) {
    if (lhs.primary_ts != rhs.primary_ts) {
      return lhs.primary_ts > rhs.primary_ts;
    }
    if (lhs.secondary_ts != rhs.secondary_ts) {
      return lhs.secondary_ts > rhs.secondary_ts;
    }
    return lhs.tie_id < rhs.tie_id;
  });

  std::vector<AgentSessionPickerRow> out;
  out.reserve(candidates.size());
  for (Candidate& candidate : candidates) {
    out.push_back(std::move(candidate.row));
  }
  return out;
}

void UnifiedQueueCoordinator::invalidate_navigation() noexcept {
  nav_cycle.clear();
  nav_next_index = 0U;
  nav_cycle_wrapped = false;
}

}  // namespace moe::parent
