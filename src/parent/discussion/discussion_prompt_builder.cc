#include "src/parent/discussion/discussion_prompt_builder.h"

#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_reducer.h"

namespace moe::parent {
namespace {

std::string_view role_label(DiscussionTurnRole const role) noexcept {
  switch (role) {
    case DiscussionTurnRole::PROPOSER:
      return "Proposer / Brief Author";
    case DiscussionTurnRole::REVIEWER:
      return "Reviewer / Challenger";
    case DiscussionTurnRole::CONTRIBUTOR:
      return "Independent Contributor";
    case DiscussionTurnRole::SYNTHESIZER:
      return "Synthesis Manager";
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

std::uint32_t latest_nudge_sequence(Discussion const& discussion) noexcept {
  return discussion.nudges.empty() ? 0U : discussion.nudges.back().sequence;
}

DiscussionUserDecision const* find_committed_decision(Discussion const& discussion,
                                                      std::string_view const decision_id,
                                                      std::uint32_t const answered_at_sequence) {
  DiscussionUserDecision const* found = nullptr;
  for (DiscussionTurn const& turn : discussion.turns) {
    for (DiscussionUserDecision const& dec : turn.deferred_user_decisions) {
      if (dec.id == decision_id && dec.raised_at_nudge_sequence < answered_at_sequence) {
        found = &dec;
      }
    }
  }
  return found;
}

void append_trailer_schema(std::ostringstream& out) {
  out << "```json\n"
      << "{\n"
      << R"(  "verdict": "PROPOSAL|AGREED|PUSHBACK",)" << "\n"
      << R"(  "hard_blocked": false,)" << "\n"
      << R"(  "hard_block_kind": "user_decision|operational",)" << "\n"
      << R"json(  "brief": "concise current recommendation (proposer only)",)json" << "\n"
      << R"(  "disputed_decision": "required on PUSHBACK",)" << "\n"
      << R"(  "evidence": "required on PUSHBACK",)" << "\n"
      << R"(  "resolution_condition": "required on PUSHBACK",)" << "\n"
      << R"(  "refs": ["path:line"],)" << "\n"
      << R"json(  "working_assumptions": ["... (proposer only)"],)json" << "\n"
      << R"(  "deferred_user_decisions": [{"id":"u1","question":"...","options":["A","B"],"recommendation":"A"}],)"
      << "\n"
      << R"(  "points": [{"point_id":"p1","revision":1,"title":"...","recommendation":"..."}],)"
      << "\n"
      << R"(  "point_stances": [{"point_id":"p1","revision":1,"stance":"support|dissent","rationale":"...","alternative":""}],)"
      << "\n"
      << R"(  "new_points": [],)" << "\n"
      << R"(  "trail": [{"title":"...","attribution":"...","summary":"...","source_turns":[1]}])"
      << "\n}\n```\n";
}

}  // namespace

std::string build_discussion_turn_prompt(Discussion const& discussion, AgentProvider const provider,
                                         DiscussionTurnRole const role,
                                         std::uint32_t const next_turn_number) {
  std::ostringstream out;
  if (role == DiscussionTurnRole::CONTRIBUTOR) {
    out << "You are " << agent_provider_display_name(provider) << " acting as " << role_label(role)
        << " of a multi-provider read-only synthesis discussion.\n";
    out << "Workspace: " << discussion.location.workspace_path.string() << " ("
        << (discussion.location.is_git_repository ? "git repository" : "non-git directory")
        << ")\n";
    out << "Do not edit any files. Keep codebase inspection targeted to the files directly "
           "relevant to this topic (avoid exhaustive repo-wide audits). Form your independent "
           "design recommendation directly from the topic below without waiting on or anchoring "
           "to other providers.\n";
    out << "Respond in clear, concise prose covering your recommended approach, key decision "
           "points and tradeoffs, working assumptions, and cited file:line references. Do NOT "
           "emit a JSON trailer.\n\n";
    out << "## Topic\n" << discussion.topic << "\n";
    return out.str();
  }

  if (role == DiscussionTurnRole::SYNTHESIZER) {
    out << "You are " << agent_provider_display_name(provider) << " acting as " << role_label(role)
        << " on Turn " << next_turn_number << " (Burst " << discussion.burst_number
        << ") of a multi-provider read-only synthesis discussion.\n";
    out << "Workspace: " << discussion.location.workspace_path.string() << " ("
        << (discussion.location.is_git_repository ? "git repository" : "non-git directory")
        << ")\n";
    out << "Do not edit any files. Synthesize the independent contributor drafts below (and any "
           "user nudges or decisions) into one concise canonical design brief and the required "
           "terminal JSON trailer.\n\n";
  } else {
    out << "You are " << agent_provider_display_name(provider) << " acting as " << role_label(role)
        << " on Turn " << next_turn_number << " (Burst " << discussion.burst_number << ", step "
        << (discussion.burst_turns_completed + 1U) << "/" << MAX_DISCUSSION_TURNS_PER_BURST
        << ") of a multi-provider read-only architecture discussion.\n";
    out << "Workspace: " << discussion.location.workspace_path.string() << " ("
        << (discussion.location.is_git_repository ? "git repository" : "non-git directory")
        << ")\n";
    out << "Do not edit any files. Keep codebase inspection targeted to the files directly "
           "relevant to this turn (avoid exhaustive repo-wide audits) so you finish promptly with "
           "a concise proposal or critique and the required terminal JSON trailer.\n\n";
  }

  out << "## Topic\n" << discussion.topic << "\n\n";

  if (role == DiscussionTurnRole::SYNTHESIZER) {
    bool any_contributor = false;
    for (DiscussionTurn const& turn : discussion.turns) {
      if (turn.role != DiscussionTurnRole::CONTRIBUTOR) {
        continue;
      }
      if (!any_contributor) {
        out << "## Independent Contributor Drafts\n";
        any_contributor = true;
      }
      out << "### Turn " << turn.turn_number << " (" << agent_provider_display_name(turn.provider)
          << " - Independent Contributor)\n";
      if (!turn.prose.empty()) {
        out << turn.prose << "\n";
      }
      out << "\n";
    }
  }

  if (!discussion.nudges.empty()) {
    out << "## User Nudges And Decisions\n";
    for (DiscussionUserNudge const& nudge : discussion.nudges) {
      out << "- [" << (nudge.addressed ? "addressed" : "NEW") << " #" << nudge.sequence << "]";
      if (!nudge.answered_decision_ids.empty()) {
        out << " [answers:";
        for (std::size_t idx = 0U; idx < nudge.answered_decision_ids.size(); ++idx) {
          out << (idx == 0U ? " " : ", ") << nudge.answered_decision_ids[idx];
        }
        out << "]";
      }
      out << " " << nudge.message << "\n";
      for (std::string const& answered_id : nudge.answered_decision_ids) {
        if (DiscussionUserDecision const* dec =
                find_committed_decision(discussion, answered_id, nudge.sequence);
            dec != nullptr) {
          out << "  - Answered [" << dec->id << "] " << dec->question;
          if (!dec->options.empty()) {
            out << " (options:";
            for (std::size_t opt_idx = 0U; opt_idx < dec->options.size(); ++opt_idx) {
              out << (opt_idx == 0U ? " " : " | ") << dec->options[opt_idx];
            }
            out << ")";
          }
          if (!dec->recommendation.empty()) {
            out << " [recommended: " << dec->recommendation << "]";
          }
          out << "\n";
        }
      }
    }
    out << "\n";
  }

  if (!discussion.current_brief.empty()) {
    out << "## Current Brief (brief_revision " << discussion.brief_revision << ")\n"
        << discussion.current_brief << "\n\n";
  }

  bool const has_unincorporated_steering =
      discussion.brief_nudge_sequence != latest_nudge_sequence(discussion);
  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  if (!summaries.empty()) {
    out << "## Current Decision Points And Provider Stances\n";
    for (DiscussionPointSummary const& summary : summaries) {
      DiscussionDecisionPoint const& point = summary.point;
      out << "- [" << discussion_point_consensus_label(summary.consensus) << "] ("
          << point.id.value() << " rev " << point.revision << ") " << point.title << ": "
          << point.recommendation;
      if (point.outside_signed_off_brief) {
        out << " [pending outside brief]";
      }
      out << "\n";
      for (DiscussionPointStance const& stance : summary.stances) {
        out << "  - " << agent_provider_display_name(stance.provider) << ": "
            << discussion_stance_label(stance.stance);
        if (!stance.rationale.empty()) {
          out << " -- " << stance.rationale;
        }
        if (stance.alternative.has_value()) {
          out << " [alternative: " << *stance.alternative << "]";
        }
        if (has_unincorporated_steering) {
          out << " (prior to latest user nudge)";
        }
        out << "\n";
      }
      for (AgentProvider const pending : summary.pending_providers) {
        out << "  - " << agent_provider_display_name(pending) << ": Pending\n";
      }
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

  out << "## Current Curated Trail\n";
  if (discussion.curated_trail.empty()) {
    out << "(empty)\n\n";
  } else {
    for (DiscussionTrailItem const& item : discussion.curated_trail) {
      out << "- [" << item.attribution << "] " << item.title << ": " << item.summary;
      if (!item.source_turns.empty()) {
        out << " (turns:";
        for (std::size_t idx = 0U; idx < item.source_turns.size(); ++idx) {
          out << (idx == 0U ? " " : ", ") << item.source_turns[idx];
        }
        out << ")";
      }
      out << "\n";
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
    out << "User decisions are closed only by explicit user answers; continue all unblocked work "
           "using explicit working_assumptions.\n\n";
  }

  if (!discussion.turns.empty() && role != DiscussionTurnRole::SYNTHESIZER) {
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
  } else if (role == DiscussionTurnRole::SYNTHESIZER) {
    std::vector<DiscussionTurn const*> prior_syntheses;
    for (DiscussionTurn const& turn : discussion.turns) {
      if (turn.role == DiscussionTurnRole::SYNTHESIZER) {
        prior_syntheses.push_back(&turn);
      }
    }
    if (!prior_syntheses.empty()) {
      out << "## Prior Synthesis Turns\n";
      std::size_t const start_index =
          prior_syntheses.size() > 3U ? prior_syntheses.size() - 3U : 0U;
      for (std::size_t idx = start_index; idx < prior_syntheses.size(); ++idx) {
        DiscussionTurn const& turn = *prior_syntheses[idx];
        out << "### Turn " << turn.turn_number << " (" << agent_provider_display_name(turn.provider)
            << " - Synthesis Manager)\n";
        if (!turn.prose.empty()) {
          out << turn.prose << "\n";
        }
      }
      out << "\n";
    }
  }

  out << "## Role Instructions\n";
  if (role == DiscussionTurnRole::SYNTHESIZER) {
    out << "- You exclusively own the canonical brief, in-brief points, working_assumptions, "
           "refs, deferred_user_decisions, and trail.\n";
    out << "- Synthesize the strongest ideas across all independent contributor drafts into the "
           "simplest viable unified design, resolving disagreements explicitly and noting key "
           "tradeoffs and attributions.\n";
    out << "- Keep the user out of the bottleneck: make explicit working assumptions and finish "
           "all unblocked design work before batching only irreducible product/scope decisions.\n";
    out << "- Return `\"verdict\": \"PROPOSAL\"`, a non-empty brief, the complete current set of "
           "at least one in-brief decision point (unique point_id values p1, p2, ...; increment "
           "revision on any material change), and explicit point_stances (`\"support\"`) for "
           "yourself on every current in-brief (point_id, revision).\n";
    out << "- Draft up to 5 curated trail bullets attributing contributor ideas (non-empty title, "
           "attribution, summary, and valid source_turns <= "
        << next_turn_number << "); pass `\"trail\": []` to clear stale entries.\n";
  } else if (role == DiscussionTurnRole::PROPOSER) {
    out << "- You exclusively own the canonical brief, in-brief points, and working_assumptions.\n";
    out << "- Propose or revise the simplest viable design (simpler is better) and state its "
           "most fragile assumption.\n";
    out << "- Keep the user out of the bottleneck: make explicit working assumptions and finish "
           "all unblocked design work before batching only irreducible product/scope decisions.\n";
    out << "- Supply a non-empty brief and the complete current set of at least one in-brief "
           "decision point (unique point_id values p1, p2, ...); increment revision on any "
           "material change to a recommendation; emit explicit point_stances for yourself on "
           "every current (point_id, revision).\n";
    out << "- Draft up to 5 curated trail bullets (non-empty title, attribution, summary, and "
           "valid source_turns <= "
        << next_turn_number << "); pass `\"trail\": []` to clear stale entries.\n";
  } else {
    out << "- Inspect cited workspace files directly and return AGREED only if you endorse the "
           "exact current brief, every current brief decision point, and the replayed curated "
           "trail.\n";
    out << "- Do NOT modify canonical brief, in-brief points, or working_assumptions (omit them "
           "or echo them unchanged); express dissent and alternatives in point_stances or add "
           "brand-new points under new_points.\n";
    out << "- Otherwise return PUSHBACK with concrete disputed_decision, evidence (path:line), "
           "and resolution_condition.\n";
    out << "- Emit explicit point_stances (support or dissent + one-line rationale; optional "
           "alternative) for every current (point_id, revision).\n";
    out << "- Fact-check the replayed curated trail attribution and prune trivial history (or "
           "pass `\"trail\": []` to clear).\n";
  }

  out << "\n## Required Output Trailer\n";
  out << "End your reply with one terminal fenced ```json block (no text after its closing ```) "
         "using snake_case keys:\n";
  append_trailer_schema(out);
  return out.str();
}

std::string build_discussion_repair_prompt(DiscussionRepairPromptInput const& input) {
  std::ostringstream out;
  out << "Your previous discussion reply (role: " << role_label(input.role) << ", turn "
      << input.turn_number << ") failed structured trailer validation:\n";
  out << "Error: " << input.parse_error << "\n\n";
  if (!input.current_points.empty()) {
    out << "## Active Decision Points\n";
    for (DiscussionDecisionPoint const& point : input.current_points) {
      out << "- (" << point.id.value() << " rev " << point.revision << ") " << point.title << ": "
          << point.recommendation << "\n";
    }
    out << "\n";
  }
  out << "## Role Contract\n";
  if (input.role == DiscussionTurnRole::PROPOSER || input.role == DiscussionTurnRole::SYNTHESIZER) {
    out << "- Supply a non-empty brief and at least one in-brief point with unique point_id "
           "values, bumping revision on any material change, and emit explicit point_stances on "
           "every current in-brief (point_id, revision).\n";
  } else {
    out << "- Do NOT modify canonical brief, in-brief points, or working_assumptions; express "
           "stances on exact (point_id, revision) values or raise new_points.\n";
  }
  out << "- Trail items must have non-empty title, attribution, summary, and source_turns in 1.."
      << input.turn_number << ".\n\n";
  out << "## Required Output Trailer Schema\n";
  append_trailer_schema(out);
  out << "\n";
  out << "Preserve the substance of your previous reply and return ONLY a valid terminal fenced "
         "```json trailer block fixing the error above (no text after the closing ```). Do not "
         "edit any files.\n\n";
  out << "Previous reply:\n" << input.previous_response << "\n";
  return out.str();
}

std::string build_coding_review_prompt(Discussion const& discussion,
                                       CodingReviewCheckpoint const& checkpoint,
                                       DiscussionSnapshot const& snapshot) {
  std::ostringstream out;
  out << "You are " << agent_provider_display_name(checkpoint.reviewer_provider)
      << " acting as cross-provider Coding Reviewer on checkpoint " << checkpoint.id.value()
      << " (pass " << checkpoint.pass_number << ", burst turn "
      << (checkpoint.burst_turns_completed + 1U) << "/" << MAX_DISCUSSION_TURNS_PER_BURST << ").\n";
  out << "Implementer: " << agent_provider_display_name(checkpoint.implementer_provider)
      << " (session " << checkpoint.implementer_session_id.value() << ")\n";
  out << "Workspace: " << discussion.location.workspace_path.string() << " (git repository)\n";
  out << "Snapshot: base=" << snapshot.base_commit << " head=" << snapshot.head_commit
      << " fingerprint=" << snapshot.fingerprint.value() << "\n";
  out << "Do not edit any files. Ground your review strictly in the captured diff snapshot, "
         "settled design brief, and implementer replies below.\n\n";

  out << "## Topic\n" << discussion.topic << "\n\n";
  if (!discussion.current_brief.empty()) {
    out << "## Settled Design Brief\n" << discussion.current_brief << "\n\n";
  }
  if (discussion.approved_handoff_prompt.has_value() &&
      !discussion.approved_handoff_prompt->empty()) {
    out << "## User-Approved Handoff Prompt\n" << *discussion.approved_handoff_prompt << "\n\n";
  }
  if (!discussion.nudges.empty()) {
    out << "## User Nudges\n";
    for (DiscussionUserNudge const& nudge : discussion.nudges) {
      out << "- [#" << nudge.sequence << "] " << nudge.message << "\n";
    }
    out << "\n";
  }

  if (snapshot.incomplete) {
    out << "## Snapshot Incomplete Warning\n";
    for (std::string const& reason : snapshot.incomplete_reasons) {
      out << "- " << reason << "\n";
    }
    out << "\n";
  }

  out << "## Captured Workspace Snapshot\n";
  if (!snapshot.status_summary.empty()) {
    out << "### Git Status\n```\n" << snapshot.status_summary << "```\n";
  }
  if (!snapshot.base_to_head_patch.empty()) {
    out << "### Committed Diff (base..HEAD)\n```diff\n" << snapshot.base_to_head_patch << "```\n";
  }
  if (!snapshot.staged_patch.empty()) {
    out << "### Staged Diff\n```diff\n" << snapshot.staged_patch << "```\n";
  }
  if (!snapshot.unstaged_patch.empty()) {
    out << "### Unstaged Diff\n```diff\n" << snapshot.unstaged_patch << "```\n";
  }
  if (!snapshot.untracked_files.empty()) {
    out << "### Captured Untracked Files\n";
    for (CapturedUntrackedFile const& file : snapshot.untracked_files) {
      out << "#### " << file.relative_path << "\n```\n" << file.contents << "\n```\n";
    }
  }
  if (!snapshot.has_changes) {
    out << "(No workspace changes detected relative to base commit.)\n";
  }
  if (!snapshot.test_output.empty()) {
    out << "### Recent Test/Build Output\n```\n" << snapshot.test_output << "\n```\n";
  }
  out << "\n";

  if (!checkpoint.findings.empty()) {
    out << "## Existing Review Findings\n";
    for (ReviewFinding const& f : checkpoint.findings) {
      out << "- (" << f.finding_id << " rev " << f.resolution_revision << ") " << f.title << ": "
          << f.proposed_resolution << "\n";
    }
    out << "\n";
  }
  if (!checkpoint.implementer_replies.empty()) {
    out << "## Live Implementer Replies\n";
    for (ImplementerReviewReply const& r : checkpoint.implementer_replies) {
      out << "- [pass " << r.pass_number << " | " << review_reply_kind_wire_name(r.kind) << "] "
          << r.summary << "\n";
      for (ReviewFindingStance const& st : r.finding_stances) {
        out << "  - stance (" << st.finding_id << "@" << st.resolution_revision
            << "): " << discussion_stance_label(st.stance) << " -- " << st.rationale << "\n";
      }
      for (std::string const& test_entry : r.tests_run) {
        out << "  - test: " << test_entry << "\n";
      }
    }
    out << "\n";
  }

  out << "## Review Instructions\n"
      << "- Return `\"verdict\": \"AGREED\"` if the current snapshot cleanly satisfies the brief "
         "and resolves all prior findings (including accepted rebuttals).\n"
      << "- Otherwise return `\"verdict\": \"PUSHBACK\"` with non-empty `disputed_decision`, "
         "`evidence`, and `resolution_condition`, plus concrete findings in `points` "
         "(using unique `point_id` values `f1`, `f2`, ..., bumping `revision` on updated "
         "recommendations), explicit reviewer `point_stances`, and `refs` (`path:line`).\n"
      << "- Keep feedback minimal, high-signal, and concrete.\n\n";

  out << "## Required Output Trailer\n"
      << "End your reply with one terminal fenced ```json block (no text after its closing ```) "
         "using snake_case keys:\n";
  append_trailer_schema(out);
  return out.str();
}

}  // namespace moe::parent
