#include "src/parent/agent/agent_session_registry.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace moe::parent {
namespace {

std::optional<std::uint64_t> parse_agent_sequence_number(std::string_view const id) noexcept {
  constexpr std::string_view PREFIX = "agent-";
  if (!id.starts_with(PREFIX)) {
    return std::nullopt;
  }
  std::string_view const suffix = id.substr(PREFIX.size());
  if (suffix.empty()) {
    return std::nullopt;
  }
  std::uint64_t value = 0U;
  auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
  if (ec != std::errc{} || ptr != suffix.data() + suffix.size()) {
    return std::nullopt;
  }
  return value;
}

constexpr int category_order(AgentSessionState const state) noexcept {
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

void validate_location(AgentSessionLocation const& location) {
  if (location.tray_key.empty()) {
    throw std::invalid_argument("agent session tray key must not be empty");
  }
  if (location.tray_label.empty()) {
    throw std::invalid_argument("agent session tray label must not be empty");
  }
}

void validate_session_invariants(AgentSession const& session) {
  validate_location(session.location);
  if (session.state == AgentSessionState::NEEDS_ACTION) {
    if (!session.needs_action_reason.has_value()) {
      throw std::invalid_argument("NEEDS_ACTION session must have a needs_action_reason");
    }
    if (session.archive_reason.has_value()) {
      throw std::invalid_argument("active session must not have an archive_reason");
    }
  } else if (session.state == AgentSessionState::ARCHIVED) {
    if (!session.archive_reason.has_value()) {
      throw std::invalid_argument("ARCHIVED session must have an archive_reason");
    }
    if (session.needs_action_reason.has_value()) {
      throw std::invalid_argument("ARCHIVED session must not have a needs_action_reason");
    }
  } else {
    if (session.needs_action_reason.has_value()) {
      throw std::invalid_argument("non-action session must not have a needs_action_reason");
    }
    if (session.archive_reason.has_value()) {
      throw std::invalid_argument("active session must not have an archive_reason");
    }
  }
}

}  // namespace

AgentSessionRegistry AgentSessionRegistry::from_snapshot(
    AgentSessionRegistrySnapshot const& snapshot) {
  AgentSessionRegistry registry;
  registry.advance_next_session_sequence(snapshot.next_session_sequence);
  for (AgentSession const& session : snapshot.sessions) {
    validate_session_invariants(session);
    if (session.provider_session_id.has_value() &&
        registry.find(session.provider, *session.provider_session_id) != nullptr) {
      throw std::invalid_argument("duplicate provider session id in snapshot");
    }
    if (std::optional<std::uint64_t> const seq = parse_agent_sequence_number(session.id.value());
        seq.has_value()) {
      registry.advance_next_session_sequence(*seq + 1U);
    }
    AgentSession sanitized = session;
    if (sanitized.prompt_snippet.has_value()) {
      sanitized.prompt_snippet = sanitize_agent_prompt_snippet(*sanitized.prompt_snippet);
    }
    auto const [iterator, inserted] = registry.sessions.emplace(sanitized.id, std::move(sanitized));
    if (!inserted) {
      throw std::invalid_argument("duplicate agent session id in snapshot");
    }
  }

  std::set<AgentSessionId> seen_priorities;
  for (AgentSessionId const& id : snapshot.priorities) {
    AgentSession const* const session = registry.find(id);
    if (session == nullptr || session->state == AgentSessionState::ARCHIVED ||
        session->state == AgentSessionState::CLOSED) {
      continue;
    }
    if (seen_priorities.insert(id).second) {
      registry.priorities.push_back(id);
    }
  }
  return registry;
}

void AgentSessionRegistry::add(AgentSessionRegistration const& registration,
                               AgentSessionTimestamp const now) {
  validate_location(registration.location);
  if (sessions.contains(registration.id)) {
    throw std::invalid_argument("duplicate agent session id: " + registration.id.value());
  }
  if (registration.provider_session_id.has_value() &&
      find(registration.provider, *registration.provider_session_id) != nullptr) {
    throw std::invalid_argument("duplicate provider session id: " +
                                registration.provider_session_id->value());
  }
  if (std::optional<std::uint64_t> const seq = parse_agent_sequence_number(registration.id.value());
      seq.has_value()) {
    advance_next_session_sequence(*seq + 1U);
  }

  AgentSession session{
      .id = registration.id,
      .provider = registration.provider,
      .provider_session_id = registration.provider_session_id,
      .location = registration.location,
      .state = AgentSessionState::SEEN_IDLE,
      .needs_action_reason = std::nullopt,
      .archive_reason = std::nullopt,
      .resume_failure_reason = std::nullopt,
      .state_entered_at = now,
      .last_activity_at = now,
      .prompt_snippet = std::nullopt,
      .spawned_by = registration.spawned_by,
      .ledger_item_id = registration.ledger_item_id,
      .spawn_depth = registration.spawn_depth,
  };
  sessions.emplace(registration.id, std::move(session));
}

AgentSession const* AgentSessionRegistry::find(AgentSessionId const& id) const {
  auto const iterator = sessions.find(id);
  return iterator == sessions.end() ? nullptr : &iterator->second;
}

AgentSession const* AgentSessionRegistry::find(AgentProvider const provider,
                                               ProviderSessionId const& provider_session_id) const {
  for (auto const& [id, session] : sessions) {
    if (session.provider == provider && session.provider_session_id == provider_session_id) {
      return &session;
    }
  }
  return nullptr;
}

AgentSession const* AgentSessionRegistry::find_active_for_pane(std::string_view const tray_key,
                                                               PaneId const pane_id) const {
  AgentSession const* best = nullptr;
  for (auto const& [id, session] : sessions) {
    if (session.state == AgentSessionState::ARCHIVED ||
        session.state == AgentSessionState::CLOSED) {
      continue;
    }
    if (session.location.tray_key != tray_key || session.location.pane_id != pane_id) {
      continue;
    }
    if (best == nullptr || session.last_activity_at > best->last_activity_at ||
        (session.last_activity_at == best->last_activity_at && session.id > best->id)) {
      best = &session;
    }
  }
  return best;
}

bool AgentSessionRegistry::attach_provider_session_id(
    AgentSessionId const& id, ProviderSessionId const& provider_session_id) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->provider_session_id.has_value()) {
    return false;
  }
  AgentSession const* const existing = find(session->provider, provider_session_id);
  if (existing != nullptr && existing->id != id) {
    return false;
  }
  session->provider_session_id = provider_session_id;
  return true;
}

bool AgentSessionRegistry::update_prompt_snippet(AgentSessionId const& id,
                                                 std::string_view const raw_prompt) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr) {
    return false;
  }
  std::optional<std::string> sanitized = sanitize_agent_prompt_snippet(raw_prompt);
  if (!sanitized.has_value() || session->prompt_snippet == sanitized) {
    return false;
  }
  session->prompt_snippet = std::move(sanitized);
  return true;
}

bool AgentSessionRegistry::relocate(AgentSessionId const& id,
                                    AgentSessionLocation const& location) {
  validate_location(location);
  AgentSession* const session = mutable_session(id);
  if (session == nullptr) {
    return false;
  }
  if (session->location == location) {
    return false;
  }
  session->location = location;
  return true;
}

std::size_t AgentSessionRegistry::update_tray_labels(
    std::function<std::string(std::string_view tray_key)> const& label_for_tray_key) {
  std::size_t updated = 0U;
  for (auto& [id, session] : sessions) {
    std::string next_label = label_for_tray_key(session.location.tray_key);
    if (!next_label.empty() && session.location.tray_label != next_label) {
      session.location.tray_label = std::move(next_label);
      ++updated;
    }
  }
  return updated;
}

bool AgentSessionRegistry::discard_unidentified_launch(AgentSessionId const& id) {
  return discard_launch(id, /*allow_identified=*/false);
}

bool AgentSessionRegistry::discard_launch(AgentSessionId const& id, bool const allow_identified) {
  auto const iterator = sessions.find(id);
  if (iterator == sessions.end()) {
    return false;
  }
  if (!allow_identified && iterator->second.provider_session_id.has_value()) {
    return false;
  }
  remove_priority(id);
  sessions.erase(iterator);
  return true;
}

bool AgentSessionRegistry::turn_started(AgentSessionId const& id, AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  if (session->state == AgentSessionState::WORKING) {
    session->last_activity_at = std::max(session->last_activity_at, now);
    return true;
  }
  enter_active_state(*session, AgentSessionState::WORKING, now, /*update_activity=*/true);
  return true;
}

bool AgentSessionRegistry::input_required(AgentSessionId const& id,
                                          AgentNeedsActionReason const reason,
                                          AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  if (session->state == AgentSessionState::NEEDS_ACTION && session->needs_action_reason == reason) {
    session->last_activity_at = std::max(session->last_activity_at, now);
    return false;
  }
  enter_active_state(*session, AgentSessionState::NEEDS_ACTION, now, /*update_activity=*/true);
  session->needs_action_reason = reason;
  return true;
}

bool AgentSessionRegistry::input_resolved(AgentSessionId const& id,
                                          AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state != AgentSessionState::NEEDS_ACTION) {
    return false;
  }
  enter_active_state(*session, AgentSessionState::WORKING, now, /*update_activity=*/true);
  return true;
}

bool AgentSessionRegistry::turn_completed(AgentSessionId const& id, bool const pane_visible,
                                          AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  AgentSessionState const next_state =
      pane_visible ? AgentSessionState::SEEN_IDLE : AgentSessionState::UNREAD_FINISHED;
  enter_active_state(*session, next_state, now, /*update_activity=*/true);
  return true;
}

bool AgentSessionRegistry::mark_visible(AgentSessionId const& id, AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state != AgentSessionState::UNREAD_FINISHED) {
    return false;
  }
  // Viewing an unread completion moves it to D (pushing it onto the D stack),
  // without refreshing meaningful activity age.
  enter_active_state(*session, AgentSessionState::SEEN_IDLE, now, /*update_activity=*/false);
  return true;
}

std::size_t AgentSessionRegistry::mark_visible_panes(std::string_view const tray_key,
                                                     std::span<PaneId const> const pane_ids,
                                                     AgentSessionTimestamp const now) {
  std::size_t acknowledged = 0U;
  for (auto& [id, session] : sessions) {
    if (session.state != AgentSessionState::UNREAD_FINISHED) {
      continue;
    }
    if (session.location.tray_key != tray_key) {
      continue;
    }
    if (std::ranges::find(pane_ids, session.location.pane_id) == pane_ids.end()) {
      continue;
    }
    enter_active_state(session, AgentSessionState::SEEN_IDLE, now, /*update_activity=*/false);
    ++acknowledged;
  }
  return acknowledged;
}

bool AgentSessionRegistry::record_activity(AgentSessionId const& id,
                                           AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED ||
      session->state == AgentSessionState::CLOSED) {
    return false;
  }
  if (now <= session->last_activity_at) {
    return false;
  }
  session->last_activity_at = now;
  return true;
}

bool AgentSessionRegistry::archive(AgentSessionId const& id, AgentArchiveReason const reason,
                                   AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr) {
    return false;
  }
  if (session->state == AgentSessionState::ARCHIVED && session->archive_reason == reason) {
    return false;
  }
  session->state = AgentSessionState::ARCHIVED;
  session->needs_action_reason = std::nullopt;
  session->archive_reason = reason;
  session->state_entered_at = now;
  remove_priority(id);
  return true;
}

bool AgentSessionRegistry::mark_closed(AgentSessionId const& id, AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED ||
      session->state == AgentSessionState::CLOSED) {
    return false;
  }
  session->state = AgentSessionState::CLOSED;
  session->needs_action_reason = std::nullopt;
  session->archive_reason = std::nullopt;
  session->state_entered_at = now;
  remove_priority(id);
  return true;
}

bool AgentSessionRegistry::mark_resume_failure(AgentSessionId const& id,
                                               AgentResumeFailureReason const reason) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr) {
    return false;
  }
  if (session->resume_failure_reason == reason) {
    return false;
  }
  session->resume_failure_reason = reason;
  return true;
}

std::size_t AgentSessionRegistry::archive_tray_sessions(std::string_view const tray_key,
                                                        AgentSessionTimestamp const now) {
  std::size_t archived = 0U;
  for (auto& [id, session] : sessions) {
    if (session.state == AgentSessionState::ARCHIVED || session.location.tray_key != tray_key) {
      continue;
    }
    session.state = AgentSessionState::ARCHIVED;
    session.needs_action_reason = std::nullopt;
    session.archive_reason = AgentArchiveReason::TRAY_REMOVED;
    session.state_entered_at = now;
    remove_priority(id);
    ++archived;
  }
  return archived;
}

bool AgentSessionRegistry::resume(AgentSessionId const& id, AgentSessionTimestamp const now) {
  AgentSession* const session = mutable_session(id);
  if (session == nullptr) {
    return false;
  }
  if (session->state != AgentSessionState::ARCHIVED &&
      session->state != AgentSessionState::CLOSED &&
      (session->state != AgentSessionState::NEEDS_ACTION ||
       session->needs_action_reason != AgentNeedsActionReason::INTERRUPTED)) {
    return false;
  }
  enter_active_state(*session, AgentSessionState::SEEN_IDLE, now, /*update_activity=*/true);
  return true;
}

std::size_t AgentSessionRegistry::archive_idle_sessions(AgentIdleExpiry const& expiry) {
  std::size_t archived = 0U;
  for (auto& [id, session] : sessions) {
    if (session.state != AgentSessionState::SEEN_IDLE &&
        session.state != AgentSessionState::CLOSED) {
      continue;
    }
    if (session.last_activity_at >= expiry.cutoff) {
      continue;
    }
    session.state = AgentSessionState::ARCHIVED;
    session.needs_action_reason = std::nullopt;
    session.archive_reason = AgentArchiveReason::IDLE_EXPIRED;
    session.state_entered_at = expiry.archived_at;
    remove_priority(id);
    ++archived;
  }
  return archived;
}

std::size_t AgentSessionRegistry::reconcile_after_restart(AgentSessionTimestamp const now) {
  std::size_t reconciled = 0U;
  std::vector<AgentSessionId> unidentified_idle;
  for (auto& [id, session] : sessions) {
    if (session.state == AgentSessionState::SEEN_IDLE && !session.provider_session_id.has_value()) {
      unidentified_idle.push_back(id);
      continue;
    }
    if (session.state == AgentSessionState::WORKING ||
        (session.state == AgentSessionState::NEEDS_ACTION &&
         session.needs_action_reason != AgentNeedsActionReason::INTERRUPTED)) {
      enter_active_state(session, AgentSessionState::NEEDS_ACTION, now, /*update_activity=*/false);
      session.needs_action_reason = AgentNeedsActionReason::INTERRUPTED;
      ++reconciled;
    }
  }
  for (AgentSessionId const& id : unidentified_idle) {
    if (discard_unidentified_launch(id)) {
      ++reconciled;
    }
  }
  return reconciled;
}

std::size_t AgentSessionRegistry::mark_stale_working_sessions(AgentStaleWorkingCheck const& check) {
  std::size_t marked = 0U;
  for (auto& [id, session] : sessions) {
    if (session.state != AgentSessionState::WORKING) {
      continue;
    }
    if (session.last_activity_at >= check.cutoff) {
      continue;
    }
    enter_active_state(session, AgentSessionState::NEEDS_ACTION, check.detected_at,
                       /*update_activity=*/false);
    session.needs_action_reason = AgentNeedsActionReason::STALE_INTEGRATION;
    ++marked;
  }
  return marked;
}

bool AgentSessionRegistry::toggle_priority(AgentSessionId const& id) {
  AgentSession const* const session = find(id);
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED ||
      session->state == AgentSessionState::CLOSED) {
    return false;
  }
  auto const iterator = std::ranges::find(priorities, id);
  if (iterator != priorities.end()) {
    priorities.erase(iterator);
  } else {
    priorities.push_back(id);
  }
  return true;
}

bool AgentSessionRegistry::move_priority(AgentSessionId const& id,
                                         AgentPriorityDirection const direction) {
  auto const iterator = std::ranges::find(priorities, id);
  if (iterator == priorities.end()) {
    return false;
  }
  auto const index = static_cast<std::size_t>(iterator - priorities.begin());
  if (direction == AgentPriorityDirection::UP) {
    if (index == 0U) {
      return false;
    }
    std::swap(priorities[index], priorities[index - 1U]);
    return true;
  }
  if (index + 1U >= priorities.size()) {
    return false;
  }
  std::swap(priorities[index], priorities[index + 1U]);
  return true;
}

std::optional<std::size_t> AgentSessionRegistry::priority_rank(AgentSessionId const& id) const {
  auto const iterator = std::ranges::find(priorities, id);
  if (iterator == priorities.end()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(iterator - priorities.begin()) + 1U;
}

std::vector<AgentSession const*> AgentSessionRegistry::ordered_active_sessions() const {
  std::vector<AgentSession const*> result;
  for (auto const& [id, session] : sessions) {
    if (session.state != AgentSessionState::ARCHIVED) {
      result.push_back(&session);
    }
  }
  std::ranges::sort(result, [this](AgentSession const* const lhs, AgentSession const* const rhs) {
    int const lhs_cat = category_order(lhs->state);
    int const rhs_cat = category_order(rhs->state);
    if (lhs_cat != rhs_cat) {
      return lhs_cat < rhs_cat;
    }
    std::optional<std::size_t> const lhs_rank = priority_rank(lhs->id);
    std::optional<std::size_t> const rhs_rank = priority_rank(rhs->id);
    if (lhs_rank.has_value() != rhs_rank.has_value()) {
      return lhs_rank.has_value();
    }
    if (lhs_rank.has_value() && *lhs_rank != *rhs_rank) {
      return *lhs_rank < *rhs_rank;
    }
    if (lhs->state_entered_at != rhs->state_entered_at) {
      if (lhs->state == AgentSessionState::SEEN_IDLE || lhs->state == AgentSessionState::CLOSED) {
        return lhs->state_entered_at > rhs->state_entered_at;
      }
      return lhs->state_entered_at < rhs->state_entered_at;
    }
    return lhs->id < rhs->id;
  });
  return result;
}

std::vector<AgentSession const*> AgentSessionRegistry::ordered_active_sessions_by_recency() const {
  std::vector<AgentSession const*> result;
  for (auto const& [id, session] : sessions) {
    if (session.state != AgentSessionState::ARCHIVED) {
      result.push_back(&session);
    }
  }
  std::ranges::sort(result, [](AgentSession const* const lhs, AgentSession const* const rhs) {
    if (lhs->last_activity_at != rhs->last_activity_at) {
      return lhs->last_activity_at > rhs->last_activity_at;
    }
    if (lhs->state_entered_at != rhs->state_entered_at) {
      return lhs->state_entered_at > rhs->state_entered_at;
    }
    return lhs->id < rhs->id;
  });
  return result;
}

std::vector<AgentSession const*> AgentSessionRegistry::ordered_archived_sessions() const {
  std::vector<AgentSession const*> result;
  for (auto const& [id, session] : sessions) {
    if (session.state == AgentSessionState::ARCHIVED) {
      result.push_back(&session);
    }
  }
  std::ranges::sort(result, [](AgentSession const* const lhs, AgentSession const* const rhs) {
    if (lhs->state_entered_at != rhs->state_entered_at) {
      return lhs->state_entered_at > rhs->state_entered_at;
    }
    if (lhs->last_activity_at != rhs->last_activity_at) {
      return lhs->last_activity_at > rhs->last_activity_at;
    }
    return lhs->id < rhs->id;
  });
  return result;
}

AgentAttentionCounts AgentSessionRegistry::attention_counts() const {
  AgentAttentionCounts counts{};
  for (auto const& [id, session] : sessions) {
    switch (session.state) {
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

void AgentSessionRegistry::advance_next_session_sequence(std::uint64_t const min_next) noexcept {
  next_session_sequence_value = std::max(next_session_sequence_value, min_next);
}

AgentSessionRegistrySnapshot AgentSessionRegistry::snapshot() const {
  AgentSessionRegistrySnapshot result;
  result.sessions.reserve(sessions.size());
  for (auto const& [id, session] : sessions) {
    result.sessions.push_back(session);
  }
  result.priorities = priorities;
  result.next_session_sequence = next_session_sequence_value;
  return result;
}

AgentSession* AgentSessionRegistry::mutable_session(AgentSessionId const& id) {
  auto const iterator = sessions.find(id);
  return iterator == sessions.end() ? nullptr : &iterator->second;
}

void AgentSessionRegistry::enter_active_state(AgentSession& session, AgentSessionState const state,
                                              AgentSessionTimestamp const now,
                                              bool const update_activity) {
  session.state = state;
  session.needs_action_reason = std::nullopt;
  session.archive_reason = std::nullopt;
  session.resume_failure_reason = std::nullopt;
  session.state_entered_at = now;
  if (update_activity) {
    session.last_activity_at = std::max(session.last_activity_at, now);
  }
}

void AgentSessionRegistry::remove_priority(AgentSessionId const& id) { std::erase(priorities, id); }

}  // namespace moe::parent
