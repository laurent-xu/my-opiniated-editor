#include "src/parent/discussion/discussion_prompt_builder.h"

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"

namespace moe::parent {
namespace {

std::string_view role_label(DiscussionTurnRole const role) noexcept {
  switch (role) {
    case DiscussionTurnRole::PROPOSER:
      return "Proposer / Brief Author";
    case DiscussionTurnRole::REVIEWER:
      return "Reviewer / Challenger";
  }
  return "Participant";
}

std::string_view verdict_label(DiscussionTurnVerdict const verdict) noexcept {
  switch (verdict) {
    case DiscussionTurnVerdict::PROPOSAL:
      return "PROPOSAL";
    case DiscussionTurnVerdict::AGREED:
      return "AGREED";
    case DiscussionTurnVerdict::PUSHBACK:
      return "PUSHBACK";
  }
  return "UNKNOWN";
}

}  // namespace

std::string build_discussion_turn_prompt(Discussion const& discussion, AgentProvider const provider,
                                         DiscussionTurnRole const role,
                                         std::uint32_t const next_turn_number) {
  std::ostringstream out;
  out << "You are " << agent_provider_display_name(provider) << " acting as " << role_label(role)
      << " on Turn " << next_turn_number << " (Burst " << discussion.burst_number << ", step "
      << (discussion.burst_turns_completed + 1U) << "/" << MAX_DISCUSSION_TURNS_PER_BURST
      << ") of a multi-provider read-only architecture discussion.\n";
  out << "Workspace: " << discussion.location.workspace_path.string() << " ("
      << (discussion.location.is_git_repository ? "git repository" : "non-git directory") << ")\n";
  out << "Do not edit any files.\n\n";

  out << "## Topic\n" << discussion.topic << "\n\n";

  if (!discussion.nudges.empty()) {
    out << "## User Nudges And Decisions\n";
    for (DiscussionUserNudge const& nudge : discussion.nudges) {
      out << "- [" << (nudge.addressed ? "addressed" : "NEW") << " #" << nudge.sequence << "] "
          << nudge.message << "\n";
    }
    out << "\n";
  }

  if (!discussion.current_brief.empty()) {
    out << "## Current Brief\n" << discussion.current_brief << "\n\n";
  }

  if (!discussion.current_points.empty()) {
    out << "## Current Decision Points\n";
    for (DiscussionDecisionPoint const& point : discussion.current_points) {
      out << "- (" << point.id.value() << " rev " << point.revision << ") " << point.title << ": "
          << point.recommendation;
      if (point.outside_signed_off_brief) {
        out << " [pending outside brief]";
      }
      out << "\n";
    }
    out << "\n";
  }

  if (!discussion.current_refs.empty()) {
    out << "## Cited Workspace References\n";
    for (std::string const& ref : discussion.current_refs) {
      out << "- " << ref << "\n";
    }
    out << "\n";
  }

  if (!discussion.working_assumptions.empty()) {
    out << "## Working Assumptions\n";
    for (std::string const& assumption : discussion.working_assumptions) {
      out << "- " << assumption << "\n";
    }
    out << "\n";
  }

  if (!discussion.batched_user_decisions.empty()) {
    out << "## Outstanding Batched User Decisions\n";
    for (DiscussionUserDecision const& dec : discussion.batched_user_decisions) {
      out << "- [" << dec.id << "] " << dec.question;
      if (!dec.options.empty()) {
        out << " (options:";
        for (std::size_t idx = 0U; idx < dec.options.size(); ++idx) {
          out << (idx == 0U ? " " : " | ") << dec.options[idx];
        }
        out << ")";
      }
      if (!dec.recommendation.empty()) {
        out << " [recommended: " << dec.recommendation << "]";
      }
      out << "\n";
    }
    out << "Only remove an outstanding question by listing its id in "
           "`resolved_user_decision_ids` once the user has actually answered it.\n\n";
  }

  if (!discussion.turns.empty()) {
    out << "## Recent Exchange\n";
    std::size_t const start_index =
        discussion.turns.size() > 4U ? discussion.turns.size() - 4U : 0U;
    for (std::size_t idx = start_index; idx < discussion.turns.size(); ++idx) {
      DiscussionTurn const& turn = discussion.turns[idx];
      out << "### Turn " << turn.turn_number << " (" << agent_provider_display_name(turn.provider)
          << " - " << verdict_label(turn.verdict) << ")\n";
      if (!turn.prose.empty()) {
        out << turn.prose << "\n";
      }
      if (turn.disputed_decision.has_value()) {
        out << "Disputed: " << *turn.disputed_decision << "\n";
      }
      if (turn.evidence.has_value()) {
        out << "Evidence: " << *turn.evidence << "\n";
      }
      if (turn.resolution_condition.has_value()) {
        out << "Resolution condition: " << *turn.resolution_condition << "\n";
      }
    }
    out << "\n";
  }

  out << "## Role Instructions\n";
  if (role == DiscussionTurnRole::PROPOSER) {
    out << "- Propose or revise the simplest viable design (simpler is better) and state its "
           "most fragile assumption.\n";
    out << "- Keep the user out of the bottleneck: make explicit working assumptions and finish "
           "all unblocked design work before batching only irreducible product/scope decisions.\n";
    out << "- Assign stable point_id values (p1, p2, ...) to key decisions; increment revision "
           "on any material change to a recommendation; emit explicit point_stances for yourself "
           "on every current (point_id, revision).\n";
    out << "- Draft up to 5 curated trail bullets attributing whose ideas and compromises "
           "mattered.\n";
  } else {
    out << "- Inspect cited workspace files directly and return AGREED only if you endorse the "
           "exact current brief, every current brief decision point, and the curated trail.\n";
    out << "- Otherwise return PUSHBACK with concrete disputed_decision, evidence (path:line), "
           "and resolution_condition.\n";
    out << "- Emit explicit point_stances (support or dissent + one-line rationale; optional "
           "alternative) for every current (point_id, revision). Raise any brand-new decision "
           "under new_points.\n";
    out << "- Fact-check trail attribution and prune trivial history.\n";
  }

  out << "\n## Required Output Trailer\n";
  out << "End your reply with one fenced ```json block using snake_case keys:\n";
  out << "```json\n"
      << "{\n"
      << R"(  "verdict": "PROPOSAL|AGREED|PUSHBACK",)" << "\n"
      << R"(  "hard_blocked": false,)" << "\n"
      << R"(  "brief": "concise current recommendation",)" << "\n"
      << R"(  "disputed_decision": "required on PUSHBACK",)" << "\n"
      << R"(  "evidence": "required on PUSHBACK",)" << "\n"
      << R"(  "resolution_condition": "required on PUSHBACK",)" << "\n"
      << R"(  "refs": ["path:line"],)" << "\n"
      << R"(  "working_assumptions": ["..."],)" << "\n"
      << R"(  "deferred_user_decisions": [{"id":"u1","question":"...","options":["A","B"],"recommendation":"A"}],)"
      << "\n"
      << R"(  "resolved_user_decision_ids": [],)" << "\n"
      << R"(  "points": [{"point_id":"p1","revision":1,"title":"...","recommendation":"..."}],)"
      << "\n"
      << R"(  "point_stances": [{"point_id":"p1","revision":1,"stance":"support|dissent","rationale":"...","alternative":""}],)"
      << "\n"
      << R"(  "new_points": [],)" << "\n"
      << R"(  "trail": [{"title":"...","attribution":"...","summary":"...","source_turns":[1,2]}])"
      << "\n}\n```\n";
  return out.str();
}

std::string build_discussion_repair_prompt(DiscussionRepairPromptInput const& input) {
  std::ostringstream out;
  out << "Your previous discussion reply failed structured trailer validation:\n";
  out << "Error: " << input.parse_error << "\n\n";
  out << "Preserve the substance of your previous reply and return ONLY a valid fenced ```json "
         "trailer block fixing the error above. Do not edit any files.\n\n";
  out << "Previous reply:\n" << input.previous_response << "\n";
  return out.str();
}

}  // namespace moe::parent
