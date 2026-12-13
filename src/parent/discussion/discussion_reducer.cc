#include "src/parent/discussion/discussion_reducer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"

namespace moe::parent {
namespace {

std::vector<AgentProvider> normalize_participants(std::vector<AgentProvider> const& participants) {
  if (participants.empty()) {
    return {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX};
  }
  std::vector<AgentProvider> unique;
  for (AgentProvider const provider : participants) {
    if (std::ranges::find(unique, provider) == unique.end()) {
      unique.push_back(provider);
    }
  }
  if (unique.size() < 2U) {
    throw std::invalid_argument("discussion requires at least two distinct providers");
  }
  return unique;
}

std::uint32_t latest_nudge_sequence(Discussion const& discussion) noexcept {
  if (discussion.nudges.empty()) {
    return 0U;
  }
  return discussion.nudges.back().sequence;
}

bool has_unaddressed_nudges(Discussion const& discussion) noexcept {
  return std::ranges::any_of(discussion.nudges,
                             [](DiscussionUserNudge const& nudge) { return !nudge.addressed; });
}

AgentProvider pick_next_provider(Discussion const& discussion) {
  if (discussion.turns.empty()) {
    return discussion.participants.front();
  }
  AgentProvider const last = discussion.turns.back().provider;
  auto const iter = std::ranges::find(discussion.participants, last);
  if (iter == discussion.participants.end()) {
    return discussion.participants.front();
  }
  auto const next_index = (static_cast<std::size_t>(iter - discussion.participants.begin()) + 1U) %
                          discussion.participants.size();
  return discussion.participants[next_index];
}

DiscussionTurnRole next_role_for_burst(Discussion const& discussion) noexcept {
  return (discussion.burst_turns_completed % 2U == 0U) ? DiscussionTurnRole::PROPOSER
                                                       : DiscussionTurnRole::REVIEWER;
}

void merge_unique_strings(std::vector<std::string>& dest, std::vector<std::string> const& added) {
  for (std::string const& item : added) {
    if (std::ranges::find(dest, item) == dest.end()) {
      dest.push_back(item);
    }
  }
}

void upsert_stance(std::vector<DiscussionPointStance>& stances, DiscussionPointStance incoming) {
  for (DiscussionPointStance& existing : stances) {
    if (existing.point_id == incoming.point_id && existing.provider == incoming.provider) {
      existing = std::move(incoming);
      return;
    }
  }
  stances.push_back(std::move(incoming));
}

bool any_point_has_dissent(std::vector<DiscussionPointSummary> const& summaries) noexcept {
  return std::ranges::any_of(summaries, [](DiscussionPointSummary const& summary) {
    return summary.consensus == DiscussionPointConsensus::CONTROVERSIAL;
  });
}

bool has_brief_point_not_agreed(std::vector<DiscussionPointSummary> const& summaries) noexcept {
  return std::ranges::any_of(summaries, [](DiscussionPointSummary const& summary) {
    return !summary.point.outside_signed_off_brief &&
           summary.consensus != DiscussionPointConsensus::AGREED;
  });
}

bool is_diminishing_returns_exchange(Discussion const& discussion) {
  if (discussion.burst_turns_completed < 4U || (discussion.burst_turns_completed % 2U) != 0U) {
    return false;
  }
  if (discussion.turns.size() < 4U) {
    return false;
  }
  std::size_t const n = discussion.turns.size();
  DiscussionTurn const& prev_proposer = discussion.turns[n - 4U];
  DiscussionTurn const& prev_reviewer = discussion.turns[n - 3U];
  DiscussionTurn const& curr_proposer = discussion.turns[n - 2U];
  DiscussionTurn const& curr_reviewer = discussion.turns[n - 1U];

  if (prev_proposer.burst_number != discussion.burst_number ||
      prev_reviewer.burst_number != discussion.burst_number ||
      curr_proposer.burst_number != discussion.burst_number ||
      curr_reviewer.burst_number != discussion.burst_number) {
    return false;
  }
  if (prev_reviewer.verdict != DiscussionTurnVerdict::PUSHBACK ||
      curr_reviewer.verdict != DiscussionTurnVerdict::PUSHBACK) {
    return false;
  }

  std::set<std::string> known_refs;
  for (std::size_t idx = 0U; idx < n - 2U; ++idx) {
    for (std::string const& ref : discussion.turns[idx].refs) {
      known_refs.insert(ref);
    }
  }
  auto adds_new_ref = [&](DiscussionTurn const& turn) {
    return std::ranges::any_of(turn.refs,
                               [&](std::string const& ref) { return !known_refs.contains(ref); });
  };
  if (adds_new_ref(curr_proposer) || adds_new_ref(curr_reviewer)) {
    return false;
  }

  if (curr_proposer.brief != prev_proposer.brief) {
    return false;
  }
  if (curr_proposer.points.size() != prev_proposer.points.size()) {
    return false;
  }
  for (std::size_t idx = 0U; idx < curr_proposer.points.size(); ++idx) {
    if (curr_proposer.points[idx].id != prev_proposer.points[idx].id ||
        curr_proposer.points[idx].recommendation != prev_proposer.points[idx].recommendation) {
      return false;
    }
  }
  if (!curr_reviewer.new_points.empty()) {
    return false;
  }
  if (curr_reviewer.disputed_decision != prev_reviewer.disputed_decision ||
      curr_reviewer.evidence != prev_reviewer.evidence ||
      curr_reviewer.resolution_condition != prev_reviewer.resolution_condition) {
    return false;
  }

  auto extract_alternatives = [](DiscussionTurn const& turn) {
    std::vector<std::pair<std::string, std::string>> alts;
    for (DiscussionPointStance const& stance : turn.point_stances) {
      if (stance.alternative.has_value()) {
        alts.emplace_back(stance.point_id.value(), *stance.alternative);
      }
    }
    std::ranges::sort(alts);
    return alts;
  };
  return extract_alternatives(curr_reviewer) == extract_alternatives(prev_reviewer);
}

std::string sanitize_utf8_display_text(std::string_view const raw) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t idx = 0U; idx < raw.size();) {
    auto const b0 = static_cast<unsigned char>(raw[idx]);
    if (b0 < 0x80U) {
      if (b0 == '\n' || b0 == '\t' || (b0 >= 0x20U && b0 != 0x7fU)) {
        out.push_back(static_cast<char>(b0));
      } else {
        out.push_back('?');
      }
      ++idx;
      continue;
    }
    std::size_t seq_len = 0U;
    bool valid = false;
    if (b0 >= 0xc2U && b0 <= 0xdfU && idx + 2U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      valid = (b1 >= 0x80U && b1 <= 0xbfU);
      seq_len = 2U;
    } else if (b0 >= 0xe0U && b0 <= 0xefU && idx + 3U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xe0U) {
        b1_ok = (b1 >= 0xa0U && b1 <= 0xbfU);
      } else if (b0 == 0xedU) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x9fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU);
      seq_len = 3U;
    } else if (b0 >= 0xf0U && b0 <= 0xf4U && idx + 4U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      auto const b3 = static_cast<unsigned char>(raw[idx + 3U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xf0U) {
        b1_ok = (b1 >= 0x90U && b1 <= 0xbfU);
      } else if (b0 == 0xf4U) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x8fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU) && (b3 >= 0x80U && b3 <= 0xbfU);
      seq_len = 4U;
    }
    if (valid) {
      out.append(raw.substr(idx, seq_len));
      idx += seq_len;
    } else {
      out.push_back('?');
      ++idx;
    }
  }
  return base::trim_ascii_whitespace(std::move(out));
}

std::string allocate_unique_decision_id(Discussion const& discussion) {
  std::set<std::string> used;
  for (DiscussionUserDecision const& existing : discussion.batched_user_decisions) {
    used.insert(existing.id);
  }
  for (DiscussionTurn const& turn : discussion.turns) {
    for (DiscussionUserDecision const& past : turn.deferred_user_decisions) {
      used.insert(past.id);
    }
  }
  for (std::size_t num = 1U;; ++num) {
    std::string candidate = "u" + std::to_string(num);
    if (!used.contains(candidate)) {
      return candidate;
    }
  }
}

void start_new_burst(Discussion& discussion, DiscussionTimestamp const now) {
  ++discussion.burst_number;
  discussion.burst_turns_completed = 0U;
  discussion.paused = false;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = std::nullopt;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

}  // namespace

Discussion create_discussion(DiscussionCreateRequest request, DiscussionTimestamp const now) {
  std::string trimmed_topic = base::trim_ascii_whitespace(request.topic);
  if (trimmed_topic.empty()) {
    throw std::invalid_argument("discussion topic must not be empty");
  }
  if (request.location.workspace_path.empty()) {
    throw std::invalid_argument("discussion workspace path must not be empty");
  }
  std::vector<AgentProvider> participants = normalize_participants(request.participants);
  Discussion discussion{
      .id = std::move(request.id),
      .topic = std::move(trimmed_topic),
      .location = std::move(request.location),
      .participants = std::move(participants),
      .state = AgentSessionState::WORKING,
      .resolution_status = DiscussionResolutionStatus::IN_PROGRESS,
      .burst_number = 1U,
      .burst_turns_completed = 0U,
      .current_brief = {},
      .current_points = {},
      .current_stances = {},
      .current_refs = {},
      .working_assumptions = {},
      .batched_user_decisions = {},
      .curated_trail = {},
      .turns = {},
      .nudges = {},
      .state_entered_at = now,
      .last_activity_at = now,
  };
  return discussion;
}

std::vector<DiscussionPointSummary> compute_point_summaries(Discussion const& discussion) {
  struct IndexedSummary {
    std::size_t index = 0U;
    DiscussionPointSummary summary;
  };

  std::vector<IndexedSummary> indexed;
  indexed.reserve(discussion.current_points.size());

  for (std::size_t idx = 0U; idx < discussion.current_points.size(); ++idx) {
    DiscussionDecisionPoint const& point = discussion.current_points[idx];
    DiscussionPointSummary summary{
        .point = point,
        .consensus = DiscussionPointConsensus::PENDING,
        .stances = {},
        .pending_providers = {},
    };

    bool has_dissent = false;
    for (AgentProvider const participant : discussion.participants) {
      std::optional<DiscussionPointStance> matched;
      for (DiscussionPointStance const& stance : discussion.current_stances) {
        if (stance.point_id == point.id && stance.revision == point.revision &&
            stance.provider == participant) {
          matched = stance;
        }
      }
      if (matched.has_value()) {
        if (matched->stance == DiscussionPointStanceKind::DISSENT) {
          has_dissent = true;
        }
        summary.stances.push_back(std::move(*matched));
      } else {
        summary.pending_providers.push_back(participant);
      }
    }

    if (has_dissent) {
      summary.consensus = DiscussionPointConsensus::CONTROVERSIAL;
    } else if (!summary.pending_providers.empty()) {
      summary.consensus = DiscussionPointConsensus::PENDING;
    } else {
      summary.consensus = DiscussionPointConsensus::AGREED;
    }
    indexed.push_back(IndexedSummary{.index = idx, .summary = std::move(summary)});
  }

  auto rank = [](DiscussionPointConsensus const consensus) noexcept -> std::uint8_t {
    switch (consensus) {
      case DiscussionPointConsensus::CONTROVERSIAL:
        return 0U;
      case DiscussionPointConsensus::PENDING:
        return 1U;
      case DiscussionPointConsensus::AGREED:
        return 2U;
    }
    return 3U;
  };

  std::ranges::stable_sort(indexed, [&](IndexedSummary const& lhs, IndexedSummary const& rhs) {
    std::uint8_t const lhs_rank = rank(lhs.summary.consensus);
    std::uint8_t const rhs_rank = rank(rhs.summary.consensus);
    if (lhs_rank != rhs_rank) {
      return lhs_rank < rhs_rank;
    }
    return lhs.index < rhs.index;
  });

  std::vector<DiscussionPointSummary> result;
  result.reserve(indexed.size());
  for (IndexedSummary& entry : indexed) {
    result.push_back(std::move(entry.summary));
  }
  return result;
}

bool is_brief_fully_verified(Discussion const& discussion) {
  if (discussion.current_brief.empty() || discussion.turns.empty()) {
    return false;
  }
  DiscussionTurn const& latest = discussion.turns.back();
  if (latest.role != DiscussionTurnRole::REVIEWER ||
      latest.verdict != DiscussionTurnVerdict::AGREED || latest.hard_blocked ||
      latest.brief_mutated) {
    return false;
  }
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  return !has_brief_point_not_agreed(summaries);
}

std::optional<DiscussionDispatchPlan> next_discussion_dispatch(Discussion const& discussion) {
  if (discussion.state != AgentSessionState::WORKING || discussion.paused ||
      discussion.active_turn_provider.has_value()) {
    return std::nullopt;
  }
  if (discussion.burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
    return std::nullopt;
  }
  return DiscussionDispatchPlan{
      .provider = pick_next_provider(discussion),
      .role = next_role_for_burst(discussion),
      .turn_number = static_cast<std::uint32_t>(discussion.turns.size() + 1U),
      .burst_number = discussion.burst_number,
      .max_nudge_sequence = latest_nudge_sequence(discussion),
  };
}

void mark_turn_dispatched(Discussion& discussion, DiscussionDispatchPlan const& plan,
                          DiscussionTimestamp const now) {
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = std::nullopt;
  discussion.active_turn_provider = plan.provider;
  discussion.active_turn_role = plan.role;
  discussion.active_turn_started_at = now;
  discussion.last_activity_at = now;
}

void apply_discussion_turn(Discussion& discussion, DiscussionTurnCommitInput input,
                           DiscussionTimestamp const now) {
  auto const turn_number = static_cast<std::uint32_t>(discussion.turns.size() + 1U);
  ParsedDiscussionTurnPayload& payload = input.payload;

  // Mark nudges that were already present when this turn was dispatched as addressed.
  for (DiscussionUserNudge& nudge : discussion.nudges) {
    if (nudge.sequence <= input.dispatched_nudge_sequence) {
      nudge.addressed = true;
    }
  }

  auto matches_exact_point_revision = [&](DiscussionPointStance const& stance) -> bool {
    return std::ranges::any_of(
        discussion.current_points, [&](DiscussionDecisionPoint const& point) {
          return point.id == stance.point_id && point.revision == stance.revision;
        });
  };

  auto apply_validated_stances = [&]() {
    for (DiscussionPointStance stance : payload.point_stances) {
      if (!matches_exact_point_revision(stance)) {
        continue;
      }
      stance.provider = input.provider;
      stance.turn_number = turn_number;
      upsert_stance(discussion.current_stances, std::move(stance));
    }
  };

  auto apply_brief_and_point_updates = [&]() -> bool {
    bool mutated = false;
    if (payload.brief.has_value() && *payload.brief != discussion.current_brief) {
      discussion.current_brief = *payload.brief;
      mutated = true;
    }

    if (!payload.points.empty()) {
      std::vector<DiscussionDecisionPoint> updated_points;
      updated_points.reserve(payload.points.size() + discussion.current_points.size());

      std::size_t previous_brief_count = 0U;
      for (DiscussionDecisionPoint const& existing : discussion.current_points) {
        if (!existing.outside_signed_off_brief) {
          ++previous_brief_count;
        }
      }
      if (payload.points.size() != previous_brief_count) {
        mutated = true;
      }

      for (DiscussionDecisionPoint incoming : payload.points) {
        incoming.outside_signed_off_brief = false;
        auto const existing_it = std::ranges::find_if(
            discussion.current_points,
            [&](DiscussionDecisionPoint const& existing) { return existing.id == incoming.id; });
        if (existing_it != discussion.current_points.end()) {
          bool const material_change = incoming.recommendation != existing_it->recommendation ||
                                       incoming.revision > existing_it->revision ||
                                       existing_it->outside_signed_off_brief;
          if (material_change) {
            mutated = true;
            std::uint32_t const effective_revision =
                incoming.recommendation != existing_it->recommendation
                    ? std::max(incoming.revision, existing_it->revision + 1U)
                    : std::max(incoming.revision, existing_it->revision);
            incoming.revision = effective_revision;
            std::erase_if(discussion.current_stances, [&](DiscussionPointStance const& stance) {
              return stance.point_id == incoming.id && stance.revision < effective_revision;
            });
          } else {
            incoming.revision = existing_it->revision;
            incoming.raised_by = existing_it->raised_by;
          }
        } else {
          mutated = true;
        }
        updated_points.push_back(std::move(incoming));
      }

      // Preserve any pending points raised outside the signed-off brief unless folded in above.
      for (DiscussionDecisionPoint const& existing : discussion.current_points) {
        if (!existing.outside_signed_off_brief) {
          continue;
        }
        bool const folded = std::ranges::any_of(
            updated_points,
            [&](DiscussionDecisionPoint const& point) { return point.id == existing.id; });
        if (!folded) {
          updated_points.push_back(existing);
        }
      }

      discussion.current_points = std::move(updated_points);

      // Drop stances belonging to points no longer present in current_points.
      std::erase_if(discussion.current_stances, [&](DiscussionPointStance const& stance) {
        return std::ranges::none_of(
            discussion.current_points,
            [&](DiscussionDecisionPoint const& point) { return point.id == stance.point_id; });
      });
    }
    return mutated;
  };

  auto append_new_points = [&]() {
    for (DiscussionDecisionPoint incoming_new : payload.new_points) {
      bool const already_present = std::ranges::any_of(
          discussion.current_points,
          [&](DiscussionDecisionPoint const& existing) { return existing.id == incoming_new.id; });
      if (!already_present) {
        incoming_new.outside_signed_off_brief = true;
        incoming_new.raised_by = input.provider;
        discussion.current_points.push_back(std::move(incoming_new));
      }
    }
  };

  // For REVIEWER turns, validate stances against the exact dispatched brief BEFORE merging any
  // reviewer-supplied edits or new points, and record whether the reviewer mutated the brief so
  // mutated briefs can never inherit earlier sign-off.
  bool brief_mutated = false;
  if (input.role == DiscussionTurnRole::REVIEWER) {
    apply_validated_stances();
    brief_mutated = apply_brief_and_point_updates();
    append_new_points();
  } else {
    brief_mutated = apply_brief_and_point_updates();
    append_new_points();
    apply_validated_stances();
  }

  merge_unique_strings(discussion.current_refs, payload.refs);
  if (!payload.working_assumptions.empty()) {
    discussion.working_assumptions = payload.working_assumptions;
  }

  // Merge deferred user decisions by ID; allocate fresh IDs when missing or ambiguously reusing an
  // existing unanswered question's ID for a different question, and remove an existing decision
  // only when its ID is explicitly listed in resolved_user_decision_ids.
  for (std::string const& resolved_id : payload.resolved_user_decision_ids) {
    std::erase_if(discussion.batched_user_decisions, [&](DiscussionUserDecision const& existing) {
      return existing.id == resolved_id;
    });
  }
  for (DiscussionUserDecision& incoming : payload.deferred_user_decisions) {
    if (incoming.id.empty()) {
      incoming.id = allocate_unique_decision_id(discussion);
      discussion.batched_user_decisions.push_back(incoming);
      continue;
    }
    auto const existing_it = std::ranges::find_if(
        discussion.batched_user_decisions,
        [&](DiscussionUserDecision const& existing) { return existing.id == incoming.id; });
    if (existing_it != discussion.batched_user_decisions.end()) {
      if (existing_it->question == incoming.question) {
        *existing_it = incoming;
      } else {
        incoming.id = allocate_unique_decision_id(discussion);
        discussion.batched_user_decisions.push_back(incoming);
      }
      continue;
    }
    bool const collides_with_historical_id =
        std::ranges::any_of(discussion.turns, [&](DiscussionTurn const& past_turn) {
          return std::ranges::any_of(
              past_turn.deferred_user_decisions,
              [&](DiscussionUserDecision const& past) { return past.id == incoming.id; });
        });
    if (collides_with_historical_id) {
      incoming.id = allocate_unique_decision_id(discussion);
    }
    discussion.batched_user_decisions.push_back(incoming);
  }

  if (!payload.trail.empty()) {
    discussion.curated_trail = payload.trail;
  }

  discussion.turns.push_back(DiscussionTurn{
      .turn_number = turn_number,
      .burst_number = discussion.burst_number,
      .provider = input.provider,
      .role = input.role,
      .verdict = payload.verdict,
      .hard_blocked = payload.hard_blocked,
      .hard_block_reason = payload.hard_block_reason,
      .prose = std::move(payload.prose),
      .brief = std::move(payload.brief),
      .disputed_decision = std::move(payload.disputed_decision),
      .evidence = std::move(payload.evidence),
      .resolution_condition = std::move(payload.resolution_condition),
      .refs = std::move(payload.refs),
      .working_assumptions = std::move(payload.working_assumptions),
      .deferred_user_decisions = std::move(payload.deferred_user_decisions),
      .resolved_user_decision_ids = std::move(payload.resolved_user_decision_ids),
      .points = std::move(payload.points),
      .point_stances = std::move(payload.point_stances),
      .new_points = std::move(payload.new_points),
      .trail = std::move(payload.trail),
      .stderr_diagnostics = std::move(input.stderr_diagnostics),
      .tool_denial_detected = input.tool_denial_detected,
      .brief_mutated = brief_mutated,
      .created_at = now,
  });

  ++discussion.burst_turns_completed;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.last_activity_at = now;

  DiscussionTurn const& committed = discussion.turns.back();

  // Hard operational/product dead-end stops immediately with Action required.
  if (committed.hard_blocked) {
    discussion.state = AgentSessionState::NEEDS_ACTION;
    discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
    discussion.needs_action_reason = DiscussionNeedsActionReason::HARD_BLOCKED;
    discussion.status_detail =
        committed.hard_block_reason.value_or("Blocked - user input required");
    discussion.state_entered_at = now;
    return;
  }

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  bool const verified = is_brief_fully_verified(discussion);
  bool const hit_cap = discussion.burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST;
  bool const diminishing_returns = is_diminishing_returns_exchange(discussion);
  bool const burst_finished = verified || hit_cap || diminishing_returns;

  if (!burst_finished) {
    if (discussion.paused) {
      discussion.state =
          input.thread_visible ? AgentSessionState::SEEN_IDLE : AgentSessionState::UNREAD_FINISHED;
      discussion.resolution_status = any_point_has_dissent(summaries)
                                         ? DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT
                                         : DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.status_detail = "Paused";
      discussion.state_entered_at = now;
      return;
    }
    discussion.state = AgentSessionState::WORKING;
    discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
    return;
  }

  // Burst reached sign-off, cap, or diminishing returns. If late nudges arrived while this final
  // turn was running and the discussion is not paused, automatically start one follow-up burst.
  if (has_unaddressed_nudges(discussion) && !discussion.paused) {
    start_new_burst(discussion, now);
    return;
  }

  if (!discussion.batched_user_decisions.empty()) {
    discussion.state = AgentSessionState::NEEDS_ACTION;
    discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
    discussion.needs_action_reason = DiscussionNeedsActionReason::BATCHED_USER_DECISION;
    discussion.status_detail =
        std::to_string(discussion.batched_user_decisions.size()) + " batched decision(s) needed";
    discussion.state_entered_at = now;
    return;
  }

  discussion.state =
      input.thread_visible ? AgentSessionState::SEEN_IDLE : AgentSessionState::UNREAD_FINISHED;
  discussion.needs_action_reason = std::nullopt;
  discussion.state_entered_at = now;

  if (verified) {
    discussion.resolution_status = DiscussionResolutionStatus::VERIFIED;
    discussion.status_detail = "Verified";
  } else if (any_point_has_dissent(summaries)) {
    discussion.resolution_status = DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT;
    discussion.status_detail =
        diminishing_returns ? "Stopped on diminishing returns" : "Reached 6-turn ceiling";
  } else {
    discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.status_detail = "Ended with pending provider stances";
  }
}

void apply_discussion_turn_failure(Discussion& discussion,
                                   DiscussionTurnFailureInput const& failure,
                                   DiscussionTimestamp const now) {
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.state = AgentSessionState::NEEDS_ACTION;
  discussion.resolution_status = DiscussionResolutionStatus::OPERATIONAL_FAILURE;
  discussion.needs_action_reason = failure.blocking_tool_denial
                                       ? DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL
                                       : DiscussionNeedsActionReason::OPERATIONAL_FAILURE;
  std::string detail = sanitize_utf8_display_text(failure.message);
  if (detail.empty()) {
    detail = failure.blocking_tool_denial ? "Blocking tool denial" : "Turn execution failed";
  }
  discussion.status_detail = std::move(detail);
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

void append_discussion_nudge(Discussion& discussion, std::string message,
                             DiscussionTimestamp const now) {
  std::string trimmed = base::trim_ascii_whitespace(std::move(message));
  if (trimmed.empty()) {
    throw std::invalid_argument("discussion nudge must not be empty");
  }
  std::uint32_t const next_seq = latest_nudge_sequence(discussion) + 1U;
  discussion.nudges.push_back(DiscussionUserNudge{
      .sequence = next_seq,
      .message = std::move(trimmed),
      .created_at = now,
      .addressed = false,
  });
  discussion.last_activity_at = now;

  if (discussion.state == AgentSessionState::WORKING || discussion.paused) {
    // Active turn is in flight or discussion is paused: keep nudge queued until the next
    // undispatched turn or explicit resume without starting a new burst prematurely.
    return;
  }

  if (discussion.state == AgentSessionState::ARCHIVED) {
    return;
  }

  // Idle or waiting on user decisions/blocker: start a fresh bounded convergence burst with the
  // non-last speaker responding first.
  start_new_burst(discussion, now);
}

void pause_discussion(Discussion& discussion) { discussion.paused = true; }

void resume_discussion(Discussion& discussion, DiscussionTimestamp const now) {
  if (discussion.state == AgentSessionState::ARCHIVED) {
    return;
  }
  discussion.paused = false;
  discussion.last_activity_at = now;
  if (discussion.state == AgentSessionState::WORKING) {
    return;
  }
  bool const unfinished_burst =
      discussion.burst_turns_completed < MAX_DISCUSSION_TURNS_PER_BURST &&
      discussion.resolution_status != DiscussionResolutionStatus::VERIFIED &&
      !is_diminishing_returns_exchange(discussion);
  if (unfinished_burst) {
    // Preserve the current burst and its turn ceiling; any queued nudges reach the next turn.
    discussion.state = AgentSessionState::WORKING;
    discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
    discussion.needs_action_reason = std::nullopt;
    discussion.status_detail = std::nullopt;
    discussion.state_entered_at = now;
    return;
  }
  if (has_unaddressed_nudges(discussion)) {
    start_new_burst(discussion, now);
  }
}

void cancel_active_discussion_turn(Discussion& discussion, DiscussionTimestamp const now) {
  if (!discussion.active_turn_provider.has_value() &&
      discussion.state != AgentSessionState::WORKING) {
    return;
  }
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.paused = true;
  discussion.state = AgentSessionState::SEEN_IDLE;
  discussion.needs_action_reason = std::nullopt;
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  if (is_brief_fully_verified(discussion)) {
    discussion.resolution_status = DiscussionResolutionStatus::VERIFIED;
  } else if (any_point_has_dissent(summaries)) {
    discussion.resolution_status = DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT;
  } else {
    discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
  }
  discussion.status_detail = "Canceled";
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

bool mark_discussion_seen(Discussion& discussion, DiscussionTimestamp const now) {
  if (discussion.state != AgentSessionState::UNREAD_FINISHED) {
    return false;
  }
  discussion.state = AgentSessionState::SEEN_IDLE;
  discussion.state_entered_at = now;
  return true;
}

bool reconcile_discussion_restart(Discussion& discussion, DiscussionTimestamp const now) {
  if (discussion.state != AgentSessionState::WORKING) {
    return false;
  }
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.state = AgentSessionState::NEEDS_ACTION;
  discussion.resolution_status = DiscussionResolutionStatus::INTERRUPTED;
  discussion.needs_action_reason = DiscussionNeedsActionReason::INTERRUPTED;
  discussion.status_detail = "Interrupted - retry turn";
  discussion.state_entered_at = now;
  return true;
}

bool retry_discussion_turn(Discussion& discussion, DiscussionTimestamp const now) {
  if (discussion.state != AgentSessionState::NEEDS_ACTION ||
      !discussion.needs_action_reason.has_value()) {
    return false;
  }
  DiscussionNeedsActionReason const reason = *discussion.needs_action_reason;
  if (reason != DiscussionNeedsActionReason::INTERRUPTED &&
      reason != DiscussionNeedsActionReason::OPERATIONAL_FAILURE &&
      reason != DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL) {
    return false;
  }
  discussion.paused = false;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = std::nullopt;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

void archive_discussion(Discussion& discussion, DiscussionTimestamp const now) {
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.paused = false;
  discussion.state = AgentSessionState::ARCHIVED;
  discussion.needs_action_reason = std::nullopt;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

}  // namespace moe::parent
