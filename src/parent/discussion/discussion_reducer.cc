#include "src/parent/discussion/discussion_reducer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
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

constexpr std::size_t MAX_FAILURE_DIAGNOSTICS_BYTES = std::size_t{64U} * 1024U;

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
  if (unique.size() != 2U) {
    throw std::invalid_argument("v1 discussion requires exactly two distinct providers");
  }
  return unique;
}

std::string trim_sv(std::string_view const raw) {
  return base::trim_ascii_whitespace(std::string(raw));
}

std::vector<std::string> normalize_string_list(std::vector<std::string> const& items) {
  std::vector<std::string> normalized;
  normalized.reserve(items.size());
  for (std::string const& item : items) {
    std::string trimmed = trim_sv(item);
    if (!trimmed.empty()) {
      normalized.push_back(std::move(trimmed));
    }
  }
  return normalized;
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

bool has_any_in_brief_point(std::vector<DiscussionDecisionPoint> const& points) noexcept {
  return std::ranges::any_of(
      points, [](DiscussionDecisionPoint const& point) { return !point.outside_signed_off_brief; });
}

bool has_brief_point_not_agreed(std::vector<DiscussionPointSummary> const& summaries) noexcept {
  return std::ranges::any_of(summaries, [](DiscussionPointSummary const& summary) {
    return !summary.point.outside_signed_off_brief &&
           summary.consensus != DiscussionPointConsensus::AGREED;
  });
}

bool points_match_canonical_in_brief(Discussion const& discussion,
                                     std::vector<DiscussionDecisionPoint> const& incoming) {
  std::vector<DiscussionDecisionPoint const*> canonical;
  for (DiscussionDecisionPoint const& point : discussion.current_points) {
    if (!point.outside_signed_off_brief) {
      canonical.push_back(&point);
    }
  }
  if (incoming.size() != canonical.size()) {
    return false;
  }
  for (DiscussionDecisionPoint const& candidate : incoming) {
    auto const iter = std::ranges::find_if(canonical, [&](DiscussionDecisionPoint const* existing) {
      return existing->id == candidate.id;
    });
    if (iter == canonical.end()) {
      return false;
    }
    DiscussionDecisionPoint const& existing = **iter;
    if (candidate.revision != existing.revision || trim_sv(candidate.title) != existing.title ||
        trim_sv(candidate.recommendation) != existing.recommendation) {
      return false;
    }
  }
  return true;
}

std::optional<std::string> reviewer_canonical_mutation_error(
    Discussion const& discussion, ParsedDiscussionTurnPayload const& payload) {
  if (payload.brief.has_value() && trim_sv(*payload.brief) != trim_sv(discussion.current_brief)) {
    return "reviewer must not modify canonical brief; express dissent via point_stances and "
           "PUSHBACK";
  }
  bool const supplied_points = payload.has_points || !payload.points.empty();
  if (supplied_points && !points_match_canonical_in_brief(discussion, payload.points)) {
    return "reviewer must not modify canonical in-brief points; express dissent via "
           "point_stances/alternative or add new_points";
  }
  bool const supplied_assumptions =
      payload.has_working_assumptions || !payload.working_assumptions.empty();
  if (supplied_assumptions && normalize_string_list(payload.working_assumptions) !=
                                  normalize_string_list(discussion.working_assumptions)) {
    return "reviewer must not modify proposer working_assumptions";
  }
  return std::nullopt;
}

bool all_in_brief_points_supported_for_current_brief(Discussion const& discussion) {
  if (!has_any_in_brief_point(discussion.current_points)) {
    return false;
  }
  for (DiscussionDecisionPoint const& point : discussion.current_points) {
    if (point.outside_signed_off_brief) {
      continue;
    }
    for (AgentProvider const participant : discussion.participants) {
      bool const supported =
          std::ranges::any_of(discussion.current_stances, [&](DiscussionPointStance const& stance) {
            return stance.point_id == point.id && stance.revision == point.revision &&
                   stance.brief_revision == discussion.brief_revision &&
                   stance.provider == participant &&
                   stance.stance == DiscussionPointStanceKind::SUPPORT;
          });
      if (!supported) {
        return false;
      }
    }
  }
  return true;
}

bool is_operational_recovery_required(Discussion const& discussion) noexcept {
  if (discussion.state != AgentSessionState::NEEDS_ACTION ||
      !discussion.needs_action_reason.has_value()) {
    return false;
  }
  DiscussionNeedsActionReason const reason = *discussion.needs_action_reason;
  return reason == DiscussionNeedsActionReason::OPERATIONAL_FAILURE ||
         reason == DiscussionNeedsActionReason::INTERRUPTED ||
         reason == DiscussionNeedsActionReason::BLOCKING_TOOL_DENIAL;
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

  if (!curr_proposer.new_points.empty() || !curr_reviewer.new_points.empty()) {
    return false;
  }

  if (curr_proposer.points.size() != prev_proposer.points.size()) {
    return false;
  }
  for (std::size_t idx = 0U; idx < curr_proposer.points.size(); ++idx) {
    if (curr_proposer.points[idx].id != prev_proposer.points[idx].id ||
        curr_proposer.points[idx].title != prev_proposer.points[idx].title ||
        curr_proposer.points[idx].recommendation != prev_proposer.points[idx].recommendation) {
      return false;
    }
  }

  if (curr_proposer.disputed_decision != prev_proposer.disputed_decision ||
      curr_proposer.evidence != prev_proposer.evidence ||
      curr_proposer.resolution_condition != prev_proposer.resolution_condition) {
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
  return extract_alternatives(curr_proposer) == extract_alternatives(prev_proposer) &&
         extract_alternatives(curr_reviewer) == extract_alternatives(prev_reviewer);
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
  discussion.burst_in_progress = true;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = std::nullopt;
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.last_failure_diagnostics.clear();
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

}  // namespace

Discussion create_discussion(DiscussionCreateRequest request, DiscussionTimestamp const now) {
  std::string trimmed_topic = base::trim_ascii_whitespace(request.topic);
  if (trimmed_topic.empty()) {
    throw std::invalid_argument("discussion topic must not be empty");
  }
  if (request.location.workspace_path.empty() || !request.location.workspace_path.is_absolute()) {
    throw std::invalid_argument("discussion workspace path must be an absolute path");
  }
  std::vector<AgentProvider> participants = normalize_participants(request.participants);
  Discussion discussion{
      .id = std::move(request.id),
      .topic = std::move(trimmed_topic),
      .location = std::move(request.location),
      .participants = std::move(participants),
      .state = AgentSessionState::WORKING,
      .resolution_status = DiscussionResolutionStatus::IN_PROGRESS,
      .paused = false,
      .burst_in_progress = true,
      .burst_number = 1U,
      .burst_turns_completed = 0U,
      .brief_revision = 0U,
      .brief_nudge_sequence = 0U,
      .summary_revision = 1U,
      .last_seen_summary_revision = 0U,
      .next_attempt_id = 1U,
      .active_attempt_id = 0U,
      .review_checkpoints = {},
      .current_brief = {},
      .current_points = {},
      .current_stances = {},
      .current_refs = {},
      .working_assumptions = {},
      .batched_user_decisions = {},
      .curated_trail = {},
      .turns = {},
      .nudges = {},
      .last_failure_diagnostics = {},
      .state_entered_at = now,
      .last_activity_at = now,
  };
  return discussion;
}

std::vector<DiscussionPointSummary> compute_point_summaries(Discussion const& discussion) {
  std::vector<DiscussionPointSummary> summaries;
  summaries.reserve(discussion.current_points.size());
  bool const has_unincorporated_steering =
      discussion.brief_nudge_sequence != latest_nudge_sequence(discussion);

  for (DiscussionDecisionPoint const& point : discussion.current_points) {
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
            stance.brief_revision == discussion.brief_revision && stance.provider == participant) {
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
    } else if (!summary.pending_providers.empty() || has_unincorporated_steering) {
      summary.consensus = DiscussionPointConsensus::PENDING;
    } else {
      summary.consensus = DiscussionPointConsensus::AGREED;
    }
    summaries.push_back(std::move(summary));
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

  std::ranges::stable_sort(
      summaries, [&](DiscussionPointSummary const& lhs, DiscussionPointSummary const& rhs) {
        return rank(lhs.consensus) < rank(rhs.consensus);
      });

  return summaries;
}

std::vector<AgentProvider> compute_alternative_pending_providers(
    Discussion const& discussion, DiscussionPointSummary const& summary,
    DiscussionPointStance const& stance) {
  if (!stance.alternative.has_value() || base::trim_ascii_whitespace(*stance.alternative).empty()) {
    return {};
  }
  std::vector<AgentProvider> pending;
  for (AgentProvider const participant : discussion.participants) {
    if (participant == stance.provider) {
      continue;
    }
    bool responded_after = false;
    for (DiscussionPointStance const& other : summary.stances) {
      if (other.provider == participant && other.turn_number > stance.turn_number) {
        responded_after = true;
        break;
      }
    }
    if (!responded_after) {
      pending.push_back(participant);
    }
  }
  return pending;
}

bool is_brief_fully_verified(Discussion const& discussion) {
  if (discussion.current_brief.empty() || discussion.brief_revision == 0U ||
      discussion.turns.empty() || !has_any_in_brief_point(discussion.current_points)) {
    return false;
  }
  if (discussion.brief_nudge_sequence != latest_nudge_sequence(discussion)) {
    return false;
  }
  if (!discussion.batched_user_decisions.empty()) {
    return false;
  }
  DiscussionTurn const& latest = discussion.turns.back();
  if (latest.role != DiscussionTurnRole::REVIEWER ||
      latest.verdict != DiscussionTurnVerdict::AGREED || latest.hard_blocked ||
      latest.brief_revision != discussion.brief_revision) {
    return false;
  }
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  return !has_brief_point_not_agreed(summaries);
}

std::optional<std::string> validate_turn_payload_for_dispatch(
    Discussion const& discussion, DiscussionTurnRole const role,
    ParsedDiscussionTurnPayload const& payload) {
  // Operational hard blocks route directly to retryable failure without mutating state.
  if (payload.hard_blocked && payload.hard_block_kind == DiscussionHardBlockKind::OPERATIONAL) {
    return std::nullopt;
  }

  std::set<std::string> seen_point_ids;
  for (DiscussionDecisionPoint const& point : payload.points) {
    if (!seen_point_ids.insert(point.id.value()).second) {
      return "duplicate decision point_id '" + point.id.value() + "' in turn payload";
    }
    if (point.revision == 0U || point.revision == std::numeric_limits<std::uint32_t>::max()) {
      return "invalid revision for point_id '" + point.id.value() + "'";
    }
  }
  for (DiscussionDecisionPoint const& point : payload.new_points) {
    if (!seen_point_ids.insert(point.id.value()).second) {
      return "duplicate decision point_id '" + point.id.value() + "' across points and new_points";
    }
    bool const exists_in_discussion = std::ranges::any_of(
        discussion.current_points,
        [&](DiscussionDecisionPoint const& existing) { return existing.id == point.id; });
    if (exists_in_discussion) {
      return "new_points id '" + point.id.value() +
             "' already exists in discussion; assign a distinct point_id";
    }
    if (point.revision == 0U || point.revision == std::numeric_limits<std::uint32_t>::max()) {
      return "invalid revision for new_point '" + point.id.value() + "'";
    }
  }
  std::set<std::string> seen_stance_ids;
  for (DiscussionPointStance const& stance : payload.point_stances) {
    if (!seen_stance_ids.insert(stance.point_id.value()).second) {
      return "duplicate point_stances entry for point_id '" + stance.point_id.value() + "'";
    }
  }

  if (payload.hard_blocked && payload.hard_block_kind == DiscussionHardBlockKind::USER_DECISION &&
      payload.deferred_user_decisions.empty() && discussion.batched_user_decisions.empty()) {
    return "hard_blocked with hard_block_kind 'user_decision' requires at least one "
           "deferred_user_decisions question (or use hard_block_kind 'operational' with "
           "hard_block_reason for tool/auth/runtime blockers)";
  }

  std::map<std::string, std::uint32_t> expected_point_revisions;
  if (role == DiscussionTurnRole::REVIEWER) {
    if (std::optional<std::string> err = reviewer_canonical_mutation_error(discussion, payload);
        err.has_value()) {
      return err;
    }
    for (DiscussionDecisionPoint const& existing : discussion.current_points) {
      expected_point_revisions[existing.id.value()] = existing.revision;
    }
    for (DiscussionDecisionPoint const& added : payload.new_points) {
      expected_point_revisions[added.id.value()] = added.revision;
    }
  } else {
    bool const has_points_field = payload.has_points || !payload.points.empty();
    if (!payload.hard_blocked) {
      std::string const resulting_brief =
          payload.brief.has_value() ? trim_sv(*payload.brief) : trim_sv(discussion.current_brief);
      if (resulting_brief.empty()) {
        return "proposer must supply a non-empty brief";
      }
      bool const resulting_has_in_brief_point =
          has_points_field ? !payload.points.empty()
                           : has_any_in_brief_point(discussion.current_points);
      if (!resulting_has_in_brief_point) {
        return "proposer must supply at least one in-brief decision point";
      }
    }
    if (has_points_field) {
      for (DiscussionDecisionPoint const& incoming : payload.points) {
        auto const existing_it = std::ranges::find_if(
            discussion.current_points,
            [&](DiscussionDecisionPoint const& existing) { return existing.id == incoming.id; });
        if (existing_it != discussion.current_points.end()) {
          bool const text_changed = trim_sv(incoming.title) != existing_it->title ||
                                    trim_sv(incoming.recommendation) != existing_it->recommendation;
          if (text_changed && incoming.revision <= existing_it->revision) {
            return "point '" + incoming.id.value() +
                   "' changed title or recommendation; increment revision above " +
                   std::to_string(existing_it->revision);
          }
          if (incoming.revision < existing_it->revision) {
            return "point '" + incoming.id.value() + "' revision cannot decrease below " +
                   std::to_string(existing_it->revision);
          }
        }
        expected_point_revisions[incoming.id.value()] = incoming.revision;
      }
      for (DiscussionDecisionPoint const& existing : discussion.current_points) {
        if (existing.outside_signed_off_brief &&
            !expected_point_revisions.contains(existing.id.value())) {
          expected_point_revisions[existing.id.value()] = existing.revision;
        }
      }
    } else {
      for (DiscussionDecisionPoint const& existing : discussion.current_points) {
        expected_point_revisions[existing.id.value()] = existing.revision;
      }
    }
    for (DiscussionDecisionPoint const& added : payload.new_points) {
      expected_point_revisions[added.id.value()] = added.revision;
    }
  }

  for (DiscussionPointStance const& stance : payload.point_stances) {
    auto const iter = expected_point_revisions.find(stance.point_id.value());
    if (iter == expected_point_revisions.end()) {
      return "point_stances references unknown point_id '" + stance.point_id.value() + "'";
    }
    if (iter->second != stance.revision) {
      return "point_stances for '" + stance.point_id.value() + "' specifies revision " +
             std::to_string(stance.revision) + " but expected revision " +
             std::to_string(iter->second);
    }
  }
  return std::nullopt;
}

std::optional<DiscussionDispatchPlan> next_discussion_dispatch(Discussion const& discussion) {
  if (discussion.state != AgentSessionState::WORKING || discussion.paused ||
      discussion.active_turn_provider.has_value() || discussion.active_attempt_id != 0U) {
    return std::nullopt;
  }
  if (discussion.burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST) {
    return std::nullopt;
  }
  return DiscussionDispatchPlan{
      .attempt_id = std::max<std::uint64_t>(1U, discussion.next_attempt_id),
      .provider = pick_next_provider(discussion),
      .role = next_role_for_burst(discussion),
      .turn_number = static_cast<std::uint32_t>(discussion.turns.size() + 1U),
      .burst_number = discussion.burst_number,
      .max_nudge_sequence = latest_nudge_sequence(discussion),
  };
}

void mark_turn_dispatched(Discussion& discussion, DiscussionDispatchPlan const& plan,
                          DiscussionTimestamp const now) {
  std::uint64_t const attempt_id = plan.attempt_id != 0U
                                       ? plan.attempt_id
                                       : std::max<std::uint64_t>(1U, discussion.next_attempt_id);
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = std::nullopt;
  discussion.active_attempt_id = attempt_id;
  discussion.next_attempt_id = std::max(discussion.next_attempt_id, attempt_id) + 1U;
  discussion.active_turn_provider = plan.provider;
  discussion.active_turn_role = plan.role;
  discussion.active_turn_started_at = now;
  discussion.last_activity_at = now;
}

bool apply_discussion_turn(Discussion& discussion, DiscussionTurnCommitInput input,
                           DiscussionTimestamp const now) {
  if (discussion.state == AgentSessionState::ARCHIVED || discussion.active_attempt_id == 0U ||
      input.attempt_id != discussion.active_attempt_id) {
    return false;
  }
  ParsedDiscussionTurnPayload& payload = input.payload;

  // Classify operational hard blocks BEFORE mutating canonical state, marking nudges addressed,
  // incrementing burst_turns_completed, or appending a committed turn so Retry re-runs this exact
  // logical turn cleanly (even on Turn 1 or Turn 6). Recognize steering/answers received after
  // dispatch so answering the last open question in flight does not turn a valid user-decision
  // blocker into a spurious operational failure.
  bool const has_steering_after_dispatch =
      latest_nudge_sequence(discussion) > input.dispatched_nudge_sequence;
  bool const had_answered_decision_after_dispatch =
      std::ranges::any_of(discussion.nudges, [&](DiscussionUserNudge const& nudge) {
        return nudge.sequence > input.dispatched_nudge_sequence &&
               !nudge.answered_decision_ids.empty();
      });
  bool const bare_unclassified_hard_block =
      payload.hard_blocked && payload.hard_block_kind == DiscussionHardBlockKind::USER_DECISION &&
      payload.deferred_user_decisions.empty() && discussion.batched_user_decisions.empty() &&
      !has_steering_after_dispatch &&
      (!payload.hard_block_reason.has_value() || trim_sv(*payload.hard_block_reason).empty());
  bool const operational_hard_block =
      payload.hard_blocked &&
      (payload.hard_block_kind == DiscussionHardBlockKind::OPERATIONAL ||
       (input.tool_denial_detected && discussion.batched_user_decisions.empty() &&
        payload.deferred_user_decisions.empty() && !had_answered_decision_after_dispatch) ||
       bare_unclassified_hard_block);
  if (operational_hard_block) {
    std::string detail = payload.hard_block_reason.has_value()
                             ? sanitize_utf8_display_text(*payload.hard_block_reason)
                             : std::string();
    if (detail.empty()) {
      detail = input.tool_denial_detected ? "Tool denied - check permissions"
                                          : "Operational blocker - retry required";
    }
    return apply_discussion_turn_failure(discussion,
                                         DiscussionTurnFailureInput{
                                             .attempt_id = input.attempt_id,
                                             .message = std::move(detail),
                                             .stderr_diagnostics = input.stderr_diagnostics,
                                             .blocking_tool_denial = input.tool_denial_detected,
                                         },
                                         now);
  }

  auto const turn_number = static_cast<std::uint32_t>(discussion.turns.size() + 1U);

  // Mark nudges as addressed once a proposer turn has incorporated them (so a reviewer turn cannot
  // prematurely mark a nudge addressed before the proposer updates the canonical brief).
  if (input.role == DiscussionTurnRole::PROPOSER) {
    for (DiscussionUserNudge& nudge : discussion.nudges) {
      if (nudge.sequence <= input.dispatched_nudge_sequence) {
        nudge.addressed = true;
      }
    }
  }

  auto matches_exact_point_revision = [&](DiscussionPointStance const& stance) -> bool {
    return std::ranges::any_of(
        discussion.current_points, [&](DiscussionDecisionPoint const& point) {
          return point.id == stance.point_id && point.revision == stance.revision;
        });
  };

  auto append_new_points = [&]() -> bool {
    bool had_collision = false;
    std::set<std::string> seen_new_ids;
    for (DiscussionDecisionPoint incoming_new : payload.new_points) {
      if (!seen_new_ids.insert(incoming_new.id.value()).second) {
        had_collision = true;
        continue;
      }
      bool const already_present = std::ranges::any_of(
          discussion.current_points,
          [&](DiscussionDecisionPoint const& existing) { return existing.id == incoming_new.id; });
      if (already_present) {
        had_collision = true;
        continue;
      }
      incoming_new.outside_signed_off_brief = true;
      incoming_new.raised_by = input.provider;
      if (incoming_new.revision == 0U) {
        incoming_new.revision = 1U;
      }
      discussion.current_points.push_back(std::move(incoming_new));
    }
    return had_collision;
  };

  std::uint32_t committed_brief_revision = discussion.brief_revision;
  std::vector<DiscussionPointStance> committed_turn_stances;
  committed_turn_stances.reserve(payload.point_stances.size());

  if (input.role == DiscussionTurnRole::PROPOSER) {
    bool brief_text_changed = false;
    if (payload.brief.has_value()) {
      std::string trimmed_brief = trim_sv(*payload.brief);
      if (trimmed_brief != trim_sv(discussion.current_brief)) {
        discussion.current_brief = std::move(trimmed_brief);
        brief_text_changed = true;
      }
    }

    bool assumptions_changed = false;
    bool const apply_assumptions =
        payload.has_working_assumptions || !payload.working_assumptions.empty();
    if (apply_assumptions) {
      std::vector<std::string> normalized = normalize_string_list(payload.working_assumptions);
      if (normalized != normalize_string_list(discussion.working_assumptions)) {
        discussion.working_assumptions = std::move(normalized);
        assumptions_changed = true;
      }
    }

    bool const steering_changed = input.dispatched_nudge_sequence > discussion.brief_nudge_sequence;
    if (!discussion.current_brief.empty() &&
        (discussion.brief_revision == 0U || brief_text_changed || assumptions_changed ||
         steering_changed)) {
      if (discussion.brief_revision < std::numeric_limits<std::uint32_t>::max()) {
        ++discussion.brief_revision;
      }
      discussion.brief_nudge_sequence = input.dispatched_nudge_sequence;
      committed_brief_revision = discussion.brief_revision;
    }

    bool const apply_points = payload.has_points || !payload.points.empty();
    if (apply_points) {
      std::vector<DiscussionDecisionPoint> updated_points;
      updated_points.reserve(payload.points.size() + discussion.current_points.size());
      std::set<std::string> seen_ids;

      for (DiscussionDecisionPoint incoming : payload.points) {
        if (!seen_ids.insert(incoming.id.value()).second) {
          continue;
        }
        incoming.outside_signed_off_brief = false;
        incoming.title = trim_sv(incoming.title);
        incoming.recommendation = trim_sv(incoming.recommendation);
        if (incoming.revision == 0U) {
          incoming.revision = 1U;
        }
        auto const existing_it = std::ranges::find_if(
            discussion.current_points,
            [&](DiscussionDecisionPoint const& existing) { return existing.id == incoming.id; });
        if (existing_it != discussion.current_points.end()) {
          bool const text_changed = incoming.title != existing_it->title ||
                                    incoming.recommendation != existing_it->recommendation;
          bool const material_change = text_changed || incoming.revision > existing_it->revision ||
                                       existing_it->outside_signed_off_brief;
          if (material_change) {
            std::uint32_t const next_rev =
                existing_it->revision < std::numeric_limits<std::uint32_t>::max()
                    ? existing_it->revision + 1U
                    : existing_it->revision;
            std::uint32_t const effective_revision =
                text_changed ? std::max(incoming.revision, next_rev)
                             : std::max(incoming.revision, existing_it->revision);
            incoming.revision = effective_revision;
            std::erase_if(discussion.current_stances, [&](DiscussionPointStance const& stance) {
              return stance.point_id == incoming.id && stance.revision < effective_revision;
            });
          } else {
            incoming.revision = existing_it->revision;
            incoming.raised_by = existing_it->raised_by;
          }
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

      std::erase_if(discussion.current_stances, [&](DiscussionPointStance const& stance) {
        return std::ranges::none_of(
            discussion.current_points,
            [&](DiscussionDecisionPoint const& point) { return point.id == stance.point_id; });
      });
    }

    static_cast<void>(append_new_points());

    std::set<std::string> seen_stance_ids;
    for (DiscussionPointStance stance : payload.point_stances) {
      if (!seen_stance_ids.insert(stance.point_id.value()).second) {
        continue;
      }
      if (!matches_exact_point_revision(stance)) {
        continue;
      }
      stance.brief_revision = discussion.brief_revision;
      stance.provider = input.provider;
      stance.turn_number = turn_number;
      committed_turn_stances.push_back(stance);
      upsert_stance(discussion.current_stances, std::move(stance));
    }
  } else {
    // REVIEWER turns NEVER mutate canonical brief, in-brief points, or working_assumptions.
    bool const conflicting_rewrite =
        reviewer_canonical_mutation_error(discussion, payload).has_value();
    bool const new_point_collision = append_new_points();
    bool invalid_stance = false;

    if (!conflicting_rewrite) {
      std::set<std::string> seen_stance_ids;
      for (DiscussionPointStance stance : payload.point_stances) {
        if (!seen_stance_ids.insert(stance.point_id.value()).second) {
          invalid_stance = true;
          continue;
        }
        if (!matches_exact_point_revision(stance)) {
          invalid_stance = true;
          // Erase any stale prior stance by this provider for the referenced point so an
          // inconsistent stance (such as dissent on a mismatched revision) cannot leave green
          // support intact.
          std::erase_if(discussion.current_stances, [&](DiscussionPointStance const& existing) {
            return existing.point_id == stance.point_id && existing.provider == input.provider;
          });
          continue;
        }
        stance.brief_revision = discussion.brief_revision;
        stance.provider = input.provider;
        stance.turn_number = turn_number;
        committed_turn_stances.push_back(stance);
        upsert_stance(discussion.current_stances, std::move(stance));
      }
    }
    if (conflicting_rewrite || new_point_collision || invalid_stance) {
      committed_brief_revision = 0U;
    }
  }

  merge_unique_strings(discussion.current_refs, payload.refs);

  // Deferred user decisions are strictly user-owned; providers may raise or refine them, never
  // resolve or withdraw them. Ignore stale repetitions of questions explicitly answered after this
  // attempt was dispatched so an in-flight provider cannot reopen an answered decision.
  auto is_stale_answered_decision = [&](DiscussionUserDecision const& incoming) -> bool {
    std::string const trimmed_question = trim_sv(incoming.question);
    for (DiscussionTurn const& past_turn : discussion.turns) {
      for (DiscussionUserDecision const& past : past_turn.deferred_user_decisions) {
        if (past.id != incoming.id || trim_sv(past.question) != trimmed_question) {
          continue;
        }
        bool const answered_after_dispatch =
            std::ranges::any_of(discussion.nudges, [&](DiscussionUserNudge const& nudge) {
              return nudge.sequence > past.raised_at_nudge_sequence &&
                     nudge.sequence > input.dispatched_nudge_sequence &&
                     std::ranges::find(nudge.answered_decision_ids, incoming.id) !=
                         nudge.answered_decision_ids.end();
            });
        if (answered_after_dispatch) {
          return true;
        }
      }
    }
    return false;
  };

  std::vector<DiscussionUserDecision> committed_deferred_decisions;
  committed_deferred_decisions.reserve(payload.deferred_user_decisions.size());
  std::uint32_t const commit_nudge_seq = latest_nudge_sequence(discussion);
  for (DiscussionUserDecision incoming : payload.deferred_user_decisions) {
    if (incoming.id.empty()) {
      incoming.id = allocate_unique_decision_id(discussion);
      incoming.raised_at_nudge_sequence = commit_nudge_seq;
      discussion.batched_user_decisions.push_back(incoming);
      committed_deferred_decisions.push_back(std::move(incoming));
      continue;
    }
    auto const existing_it = std::ranges::find_if(
        discussion.batched_user_decisions,
        [&](DiscussionUserDecision const& existing) { return existing.id == incoming.id; });
    if (existing_it != discussion.batched_user_decisions.end()) {
      if (trim_sv(existing_it->question) == trim_sv(incoming.question)) {
        incoming.raised_at_nudge_sequence = existing_it->raised_at_nudge_sequence;
        *existing_it = incoming;
      } else {
        incoming.id = allocate_unique_decision_id(discussion);
        incoming.raised_at_nudge_sequence = commit_nudge_seq;
        discussion.batched_user_decisions.push_back(incoming);
      }
      committed_deferred_decisions.push_back(std::move(incoming));
      continue;
    }
    if (is_stale_answered_decision(incoming)) {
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
    incoming.raised_at_nudge_sequence = commit_nudge_seq;
    discussion.batched_user_decisions.push_back(incoming);
    committed_deferred_decisions.push_back(std::move(incoming));
  }

  if (payload.has_trail || !payload.trail.empty()) {
    discussion.curated_trail = payload.trail;
  }

  discussion.turns.push_back(DiscussionTurn{
      .turn_number = turn_number,
      .burst_number = discussion.burst_number,
      .provider = input.provider,
      .role = input.role,
      .verdict = payload.verdict,
      .hard_blocked = payload.hard_blocked,
      .hard_block_kind = payload.hard_block_kind,
      .hard_block_reason = payload.hard_block_reason,
      .prose = std::move(payload.prose),
      .brief = std::move(payload.brief),
      .disputed_decision = std::move(payload.disputed_decision),
      .evidence = std::move(payload.evidence),
      .resolution_condition = std::move(payload.resolution_condition),
      .refs = std::move(payload.refs),
      .working_assumptions = std::move(payload.working_assumptions),
      .deferred_user_decisions = std::move(committed_deferred_decisions),
      .points = std::move(payload.points),
      .point_stances = std::move(committed_turn_stances),
      .new_points = std::move(payload.new_points),
      .trail = std::move(payload.trail),
      .stderr_diagnostics = std::move(input.stderr_diagnostics),
      .tool_denial_detected = input.tool_denial_detected,
      .brief_revision = committed_brief_revision,
      .created_at = now,
  });

  ++discussion.burst_turns_completed;
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.last_failure_diagnostics.clear();
  ++discussion.summary_revision;
  discussion.last_activity_at = now;

  DiscussionTurn const& committed = discussion.turns.back();

  if (committed.hard_blocked) {
    // Product hard block: process any user nudge that arrived after this turn was dispatched
    // before escalating.
    if (latest_nudge_sequence(discussion) > input.dispatched_nudge_sequence) {
      if (!discussion.paused) {
        start_new_burst(discussion, now);
        return true;
      }
      if (discussion.batched_user_decisions.empty()) {
        discussion.burst_in_progress = false;
        discussion.state = AgentSessionState::UNREAD_FINISHED;
        discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
        discussion.needs_action_reason = std::nullopt;
        discussion.status_detail = "Pending re-review after user nudge";
        discussion.state_entered_at = now;
        return true;
      }
    }

    discussion.burst_in_progress = false;
    discussion.state = AgentSessionState::NEEDS_ACTION;
    discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
    discussion.needs_action_reason = DiscussionNeedsActionReason::HARD_BLOCKED;
    discussion.status_detail =
        committed.hard_block_reason.value_or("Blocked - user input required");
    discussion.state_entered_at = now;
    return true;
  }

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  bool const brief_agreed_by_providers =
      !discussion.current_brief.empty() && discussion.brief_revision > 0U &&
      discussion.brief_nudge_sequence == input.dispatched_nudge_sequence &&
      committed.role == DiscussionTurnRole::REVIEWER &&
      committed.verdict == DiscussionTurnVerdict::AGREED &&
      committed.brief_revision == discussion.brief_revision &&
      all_in_brief_points_supported_for_current_brief(discussion);
  bool const verified = is_brief_fully_verified(discussion);
  bool const hit_cap = discussion.burst_turns_completed >= MAX_DISCUSSION_TURNS_PER_BURST;
  bool const diminishing_returns = is_diminishing_returns_exchange(discussion);
  bool const burst_finished = brief_agreed_by_providers || hit_cap || diminishing_returns;

  if (!burst_finished) {
    if (discussion.paused) {
      discussion.burst_in_progress = true;
      discussion.state = AgentSessionState::UNREAD_FINISHED;
      discussion.resolution_status = any_point_has_dissent(summaries)
                                         ? DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT
                                         : DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.status_detail = "Paused";
      discussion.state_entered_at = now;
      return true;
    }
    discussion.burst_in_progress = true;
    discussion.state = AgentSessionState::WORKING;
    discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
    return true;
  }

  // Burst reached sign-off, cap, or diminishing returns.
  discussion.burst_in_progress = false;

  // If late nudges arrived while this final turn was running and the discussion is not paused,
  // automatically start one follow-up burst.
  if (has_unaddressed_nudges(discussion) && !discussion.paused) {
    start_new_burst(discussion, now);
    return true;
  }

  if (!discussion.batched_user_decisions.empty()) {
    discussion.state = AgentSessionState::NEEDS_ACTION;
    discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
    discussion.needs_action_reason = DiscussionNeedsActionReason::BATCHED_USER_DECISION;
    discussion.status_detail =
        std::to_string(discussion.batched_user_decisions.size()) + " batched decision(s) needed";
    discussion.state_entered_at = now;
    return true;
  }

  discussion.state = AgentSessionState::UNREAD_FINISHED;
  discussion.needs_action_reason = std::nullopt;
  discussion.state_entered_at = now;

  if (verified) {
    discussion.resolution_status = DiscussionResolutionStatus::VERIFIED;
    discussion.status_detail = "Verified";
  } else if (any_point_has_dissent(summaries)) {
    discussion.resolution_status = DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT;
    discussion.status_detail =
        diminishing_returns ? "Stopped on diminishing returns" : "Reached 6-turn ceiling";
  } else if (discussion.brief_nudge_sequence != latest_nudge_sequence(discussion)) {
    discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.status_detail = "Pending re-review after user nudge";
  } else {
    discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.status_detail = "Ended with pending provider stances";
  }
  return true;
}

bool apply_discussion_turn_failure(Discussion& discussion,
                                   DiscussionTurnFailureInput const& failure,
                                   DiscussionTimestamp const now) {
  if (discussion.state == AgentSessionState::ARCHIVED || discussion.active_attempt_id == 0U ||
      failure.attempt_id != discussion.active_attempt_id) {
    return false;
  }
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.burst_in_progress = false;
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
  discussion.last_failure_diagnostics =
      failure.stderr_diagnostics.substr(0U, MAX_FAILURE_DIAGNOSTICS_BYTES);
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

void append_discussion_nudge(Discussion& discussion, std::string message,
                             DiscussionTimestamp const now,
                             std::vector<std::string> const& answered_decision_ids) {
  std::string trimmed = base::trim_ascii_whitespace(std::move(message));
  if (trimmed.empty()) {
    throw std::invalid_argument("discussion nudge must not be empty");
  }
  // R8-H5: Treat validated historical and active decision IDs as opaque identifiers without
  // trimming whitespace so distinct IDs like " u" and "u" never alias when answered.
  std::vector<std::string> normalized_answered;
  for (std::string const& candidate : answered_decision_ids) {
    if (!is_valid_discussion_identifier(candidate)) {
      continue;
    }
    bool const matches_open = std::ranges::any_of(
        discussion.batched_user_decisions,
        [&](DiscussionUserDecision const& existing) { return existing.id == candidate; });
    if (matches_open &&
        std::ranges::find(normalized_answered, candidate) == normalized_answered.end()) {
      normalized_answered.push_back(candidate);
    }
  }
  std::uint32_t const next_seq = latest_nudge_sequence(discussion) + 1U;

  // Parent-owned answer boundary: close only open decisions raised strictly before this response
  // whose IDs the user explicitly answered.
  if (!normalized_answered.empty()) {
    std::erase_if(discussion.batched_user_decisions, [&](DiscussionUserDecision const& existing) {
      return existing.raised_at_nudge_sequence < next_seq &&
             std::ranges::find(normalized_answered, existing.id) != normalized_answered.end();
    });
  }

  discussion.nudges.push_back(DiscussionUserNudge{
      .sequence = next_seq,
      .message = std::move(trimmed),
      .answered_decision_ids = std::move(normalized_answered),
      .created_at = now,
      .addressed = false,
  });
  ++discussion.summary_revision;
  discussion.last_activity_at = now;

  // Immediately invalidate any prior settled status (Verified OR Recommendation with Dissent)
  // until providers incorporate the new steering, even when paused.
  if (discussion.resolution_status == DiscussionResolutionStatus::VERIFIED ||
      discussion.resolution_status == DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT ||
      discussion.status_detail == "Verified") {
    discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.status_detail = "Pending re-review after user nudge";
  }

  if (discussion.state == AgentSessionState::WORKING || discussion.paused ||
      is_operational_recovery_required(discussion)) {
    return;
  }

  if (discussion.state == AgentSessionState::ARCHIVED) {
    return;
  }

  start_new_burst(discussion, now);
}

void pause_discussion(Discussion& discussion) {
  discussion.paused = true;
  if (discussion.state == AgentSessionState::WORKING &&
      !discussion.active_turn_provider.has_value()) {
    std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
    discussion.state = AgentSessionState::SEEN_IDLE;
    discussion.resolution_status = any_point_has_dissent(summaries)
                                       ? DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT
                                       : DiscussionResolutionStatus::UNVERIFIED_PENDING;
    discussion.status_detail = "Paused";
    ++discussion.summary_revision;
  }
}

void resume_discussion(Discussion& discussion, DiscussionTimestamp const now) {
  if (discussion.state == AgentSessionState::ARCHIVED || !discussion.paused) {
    return;
  }
  discussion.paused = false;
  discussion.last_activity_at = now;
  if (discussion.state == AgentSessionState::WORKING ||
      is_operational_recovery_required(discussion)) {
    return;
  }
  if (discussion.state == AgentSessionState::NEEDS_ACTION) {
    if (has_unaddressed_nudges(discussion)) {
      start_new_burst(discussion, now);
    }
    return;
  }
  if (discussion.burst_in_progress &&
      discussion.burst_turns_completed < MAX_DISCUSSION_TURNS_PER_BURST) {
    // Resume the paused mid-burst exchange while preserving its turn ceiling.
    discussion.state = AgentSessionState::WORKING;
    discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
    discussion.needs_action_reason = std::nullopt;
    discussion.status_detail = std::nullopt;
    ++discussion.summary_revision;
    discussion.state_entered_at = now;
    return;
  }
  if (has_unaddressed_nudges(discussion)) {
    start_new_burst(discussion, now);
  }
}

void cancel_active_discussion_turn(Discussion& discussion, DiscussionTimestamp const now) {
  if (!discussion.active_turn_provider.has_value() && discussion.active_attempt_id == 0U &&
      discussion.state != AgentSessionState::WORKING) {
    return;
  }
  discussion.active_attempt_id = 0U;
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
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

bool mark_discussion_seen(Discussion& discussion, std::uint64_t const seen_summary_revision,
                          DiscussionTimestamp const now) {
  if (seen_summary_revision != discussion.summary_revision) {
    return false;
  }
  discussion.last_seen_summary_revision = seen_summary_revision;
  if (discussion.state != AgentSessionState::UNREAD_FINISHED) {
    return false;
  }
  discussion.state = AgentSessionState::SEEN_IDLE;
  discussion.state_entered_at = now;
  return true;
}

bool reconcile_discussion_restart(Discussion& discussion, DiscussionTimestamp const now) {
  bool reconciled = false;
  for (CodingReviewCheckpoint& checkpoint : discussion.review_checkpoints) {
    if (checkpoint.status == ReviewCheckpointStatus::REVIEWING ||
        checkpoint.active_attempt_id != 0U) {
      checkpoint.active_attempt_id = 0U;
      checkpoint.status = ReviewCheckpointStatus::FAILED;
      checkpoint.status_notice = "Interrupted by restart -- run Review diff again.";
      checkpoint.updated_at = now;
      reconciled = true;
    }
  }
  if (discussion.state != AgentSessionState::WORKING) {
    if (reconciled) {
      ++discussion.summary_revision;
      discussion.last_activity_at = now;
    }
    return reconciled;
  }
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.burst_in_progress = false;
  discussion.state = AgentSessionState::NEEDS_ACTION;
  discussion.resolution_status = DiscussionResolutionStatus::INTERRUPTED;
  discussion.needs_action_reason = DiscussionNeedsActionReason::INTERRUPTED;
  discussion.status_detail = "Interrupted - retry turn";
  ++discussion.summary_revision;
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
  discussion.burst_in_progress = true;
  discussion.state = AgentSessionState::WORKING;
  discussion.resolution_status = DiscussionResolutionStatus::IN_PROGRESS;
  discussion.needs_action_reason = std::nullopt;
  discussion.status_detail = std::nullopt;
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.last_failure_diagnostics.clear();
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

void archive_discussion(Discussion& discussion, DiscussionTimestamp const now) {
  // Record whether this discussion genuinely reached a settled burst boundary before archiving
  // so reopening an interrupted/unfinished exchange can never fabricate settlement eligibility.
  discussion.settled_before_archive =
      !discussion.burst_in_progress && !has_unaddressed_nudges(discussion) &&
      !base::trim_ascii_whitespace(discussion.current_brief).empty() &&
      (discussion.resolution_status == DiscussionResolutionStatus::VERIFIED ||
       discussion.resolution_status == DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.paused = false;
  discussion.burst_in_progress = false;
  discussion.state = AgentSessionState::ARCHIVED;
  discussion.needs_action_reason = std::nullopt;
  ++discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
}

bool reopen_archived_discussion(Discussion& discussion, DiscussionTimestamp const now) {
  if (discussion.state != AgentSessionState::ARCHIVED) {
    return false;
  }
  bool const was_settled = discussion.settled_before_archive;
  discussion.settled_before_archive = false;
  discussion.active_attempt_id = 0U;
  discussion.active_turn_provider = std::nullopt;
  discussion.active_turn_role = std::nullopt;
  discussion.active_turn_started_at = std::nullopt;
  discussion.paused = false;
  discussion.burst_in_progress = false;
  if (!discussion.batched_user_decisions.empty()) {
    discussion.state = AgentSessionState::NEEDS_ACTION;
    discussion.resolution_status = DiscussionResolutionStatus::NEEDS_USER_DECISION;
    discussion.needs_action_reason = DiscussionNeedsActionReason::BATCHED_USER_DECISION;
    discussion.status_detail =
        std::to_string(discussion.batched_user_decisions.size()) + " batched decision(s) needed";
  } else {
    std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
    discussion.state = AgentSessionState::SEEN_IDLE;
    discussion.needs_action_reason = std::nullopt;
    bool const settled_dissent_ready =
        was_settled && !has_unaddressed_nudges(discussion) &&
        !base::trim_ascii_whitespace(discussion.current_brief).empty() &&
        discussion.turns.size() >= discussion.participants.size() &&
        any_point_has_dissent(summaries);
    if (has_unaddressed_nudges(discussion)) {
      discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.status_detail = "Pending re-review after user nudge";
    } else if (was_settled && is_brief_fully_verified(discussion)) {
      discussion.resolution_status = DiscussionResolutionStatus::VERIFIED;
      discussion.status_detail = "Verified";
    } else if (settled_dissent_ready) {
      discussion.resolution_status = DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT;
      discussion.status_detail = "Reopened";
    } else {
      discussion.resolution_status = DiscussionResolutionStatus::UNVERIFIED_PENDING;
      discussion.status_detail = "Reopened";
    }
  }
  ++discussion.summary_revision;
  discussion.last_seen_summary_revision = discussion.summary_revision;
  discussion.state_entered_at = now;
  discussion.last_activity_at = now;
  return true;
}

}  // namespace moe::parent
