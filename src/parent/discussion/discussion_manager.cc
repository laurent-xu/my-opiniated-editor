#include "src/parent/discussion/discussion_manager.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/discussion/discussion_reducer.h"

namespace moe::parent {
namespace {

std::uint64_t next_sequence_from_discussions(std::vector<Discussion> const& discussions) {
  std::uint64_t highest = 0U;
  constexpr std::string_view PREFIX = "disc-";
  for (Discussion const& discussion : discussions) {
    std::string_view const raw = discussion.id.value();
    if (!raw.starts_with(PREFIX)) {
      continue;
    }
    std::string_view const suffix = raw.substr(PREFIX.size());
    std::uint64_t value = 0U;
    auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
    if (ec == std::errc{} && ptr == suffix.data() + suffix.size()) {
      highest = std::max(highest, value);
    }
  }
  return highest + 1U;
}

std::string truncate_utf8_prefix(std::string_view const input, std::size_t const max_bytes,
                                 bool& truncated) {
  if (input.size() <= max_bytes) {
    truncated = false;
    return std::string(input);
  }
  truncated = true;
  constexpr std::string_view SUFFIX = "\n... [truncated]";
  if (max_bytes <= SUFFIX.size()) {
    return std::string(SUFFIX.substr(0U, max_bytes));
  }
  std::size_t cut = max_bytes - SUFFIX.size();
  while (cut > 0U && (static_cast<unsigned char>(input[cut]) & 0xC0U) == 0x80U) {
    --cut;
  }
  std::string out(input.substr(0U, cut));
  out.append(SUFFIX);
  return out;
}

std::size_t estimate_turn_bytes(DiscussionTurn const& turn) {
  std::size_t total = 256U + turn.prose.size() + turn.stderr_diagnostics.size();
  if (turn.brief.has_value()) {
    total += turn.brief->size();
  }
  if (turn.disputed_decision.has_value()) {
    total += turn.disputed_decision->size();
  }
  if (turn.evidence.has_value()) {
    total += turn.evidence->size();
  }
  if (turn.resolution_condition.has_value()) {
    total += turn.resolution_condition->size();
  }
  for (std::string const& ref : turn.refs) {
    total += ref.size() + 8U;
  }
  for (std::string const& assumption : turn.working_assumptions) {
    total += assumption.size() + 8U;
  }
  for (DiscussionDecisionPoint const& pt : turn.points) {
    total += pt.id.value().size() + pt.title.size() + pt.recommendation.size() + 64U;
  }
  for (DiscussionPointStance const& st : turn.point_stances) {
    total += st.point_id.value().size() + st.rationale.size() + 64U;
    if (st.alternative.has_value()) {
      total += st.alternative->size();
    }
  }
  for (DiscussionTrailItem const& item : turn.trail) {
    total += item.title.size() + item.attribution.size() + item.summary.size() + 48U;
  }
  return total;
}

}  // namespace

DiscussionTimestamp current_discussion_timestamp() {
  auto const now = std::chrono::system_clock::now();
  return DiscussionTimestamp(
      std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
}

DiscussionProviderCommandConfig configured_discussion_provider_config() {
  DiscussionProviderCommandConfig config;
  config.commands = configured_agent_provider_commands();
  if (char const* const raw_timeout = std::getenv("MOE_DISCUSSION_TURN_TIMEOUT_MS");
      raw_timeout != nullptr && raw_timeout[0] != '\0') {
    std::string_view const view(raw_timeout);
    std::int64_t parsed = 0;
    auto const [ptr, ec] = std::from_chars(view.data(), view.data() + view.size(), parsed);
    if (ec == std::errc{} && ptr == view.data() + view.size() && parsed >= 250 &&
        parsed <= 3600000) {
      config.turn_timeout = std::chrono::milliseconds(parsed);
    }
  }
  return config;
}

bool detect_git_repository(std::filesystem::path const& workspace_path) {
  std::error_code ec;
  if (workspace_path.empty() || !std::filesystem::exists(workspace_path, ec)) {
    return false;
  }
  std::filesystem::path current = workspace_path;
  while (!current.empty()) {
    std::filesystem::path const git_entry = current / ".git";
    if (std::filesystem::exists(git_entry, ec)) {
      return true;
    }
    std::filesystem::path const parent = current.parent_path();
    if (parent == current) {
      break;
    }
    current = parent;
  }
  return false;
}

DiscussionLocationResolution resolve_discussion_location(DiscussionLocationInput const& input) {
  std::string trimmed = base::trim_ascii_whitespace(std::string(input.workspace_path));
  if (trimmed.empty()) {
    return {.error = "Discussion workspace directory is required."};
  }
  if (trimmed == "~" || trimmed.starts_with("~/")) {
    char const* const home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') {
      return {.error = "Cannot expand '~' without HOME set."};
    }
    if (trimmed == "~") {
      trimmed = home;
    } else {
      trimmed = std::string(home) + trimmed.substr(1U);
    }
  }

  std::filesystem::path const raw_path(trimmed);
  if (!raw_path.is_absolute()) {
    return {.error = "Discussion workspace must be an absolute directory path."};
  }

  std::error_code ec;
  if (!std::filesystem::exists(raw_path, ec) || ec) {
    return {.error = "Discussion workspace directory does not exist: " + raw_path.string()};
  }
  if (!std::filesystem::is_directory(raw_path, ec) || ec) {
    return {.error = "Discussion workspace path is not a directory: " + raw_path.string()};
  }

  std::filesystem::path resolved = std::filesystem::weakly_canonical(raw_path, ec);
  if (ec || resolved.empty()) {
    resolved = raw_path.lexically_normal();
  }

  std::string label = base::trim_ascii_whitespace(std::string(input.tray_label));
  if (label.empty()) {
    label = resolved.filename().string();
    if (label.empty()) {
      label = resolved.string();
    }
  }
  std::string key = base::trim_ascii_whitespace(std::string(input.tray_key));
  if (key.empty()) {
    key = "external:" + resolved.string();
  }

  return DiscussionLocationResolution{
      .location =
          DiscussionLocation{
              .tray_key = std::move(key),
              .tray_label = std::move(label),
              .workspace_path = resolved,
              .is_git_repository = detect_git_repository(resolved),
          },
      .error = std::nullopt,
  };
}

DiscussionTranscriptPage slice_discussion_transcript(
    Discussion const& discussion, DiscussionTranscriptPageRequest const& request) {
  std::size_t const clamped_turns = std::clamp<std::size_t>(
      request.max_turns == 0U ? DEFAULT_DISCUSSION_TRANSCRIPT_PAGE_TURNS : request.max_turns, 1U,
      MAX_DISCUSSION_TRANSCRIPT_PAGE_TURNS);
  std::size_t const clamped_bytes = std::clamp<std::size_t>(
      request.max_bytes == 0U ? MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES : request.max_bytes, 4096U,
      MAX_DISCUSSION_TRANSCRIPT_PAGE_BYTES);

  DiscussionTranscriptPage page{
      .discussion_id = discussion.id,
      .total_turns = discussion.turns.size(),
      .from_index = std::min(request.from_index, discussion.turns.size()),
      .next_index = std::min(request.from_index, discussion.turns.size()),
      .has_more = false,
      .turns = {},
  };

  std::size_t used_bytes = 0U;
  for (std::size_t index = page.from_index;
       index < discussion.turns.size() && page.turns.size() < clamped_turns; ++index) {
    DiscussionTurn copy = discussion.turns[index];
    bool prose_truncated = false;
    bool stderr_truncated = false;
    std::size_t const per_field_budget =
        std::min(MAX_SINGLE_TRANSCRIPT_TURN_BYTES, clamped_bytes / 2U);
    copy.prose = truncate_utf8_prefix(copy.prose, per_field_budget, prose_truncated);
    copy.stderr_diagnostics =
        truncate_utf8_prefix(copy.stderr_diagnostics, per_field_budget / 2U, stderr_truncated);
    if (copy.brief.has_value() && copy.brief->size() > per_field_budget) {
      bool brief_truncated = false;
      copy.brief = truncate_utf8_prefix(*copy.brief, per_field_budget, brief_truncated);
    }

    std::size_t const turn_bytes = estimate_turn_bytes(copy);
    if (!page.turns.empty() && used_bytes + turn_bytes > clamped_bytes) {
      break;
    }
    used_bytes += turn_bytes;
    page.turns.push_back(DiscussionTranscriptPageTurn{
        .turn = std::move(copy),
        .prose_truncated = prose_truncated,
        .stderr_truncated = stderr_truncated,
    });
    page.next_index = index + 1U;
  }

  page.has_more = page.next_index < discussion.turns.size();
  return page;
}

std::string build_discussion_handoff_prompt(Discussion const& discussion) {
  std::ostringstream out;
  out << "Implement the agreed design for: " << discussion.topic << "\n";
  out << "Workspace: " << discussion.location.workspace_path.string() << " ("
      << (discussion.location.is_git_repository ? "Git repository" : "Non-Git directory") << ")\n";
  out << "Discussion status: " << discussion_resolution_status_label(discussion.resolution_status)
      << "\n\n";

  if (!discussion.current_brief.empty()) {
    out << "## Executive Brief\n" << discussion.current_brief << "\n\n";
  }

  if (!discussion.working_assumptions.empty()) {
    out << "## Working Assumptions\n";
    for (std::string const& assumption : discussion.working_assumptions) {
      out << "- " << assumption << "\n";
    }
    out << "\n";
  }

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  if (!summaries.empty()) {
    out << "## Decision Points\n";
    for (DiscussionPointSummary const& summary : summaries) {
      out << "- [" << discussion_point_consensus_label(summary.consensus) << "] "
          << summary.point.title << " (" << summary.point.id.value()
          << "): " << summary.point.recommendation << "\n";
      for (DiscussionPointStance const& stance : summary.stances) {
        if (stance.stance == DiscussionPointStanceKind::DISSENT) {
          out << "  - Dissent (" << agent_provider_display_name(stance.provider)
              << "): " << stance.rationale;
          if (stance.alternative.has_value()) {
            out << " | Alternative: " << *stance.alternative;
          }
          out << "\n";
        }
      }
    }
    out << "\n";
  }

  if (!discussion.batched_user_decisions.empty()) {
    out << "## Open User Decisions To Respect\n";
    for (DiscussionUserDecision const& dec : discussion.batched_user_decisions) {
      out << "- (" << dec.id << ") " << dec.question;
      if (!dec.recommendation.empty()) {
        out << " [Recommended: " << dec.recommendation << "]";
      }
      out << "\n";
    }
    out << "\n";
  }

  if (!discussion.current_refs.empty()) {
    out << "## Key References\n";
    for (std::string const& ref : discussion.current_refs) {
      out << "- " << ref << "\n";
    }
    out << "\n";
  }

  out << "Proceed with a minimal, well-tested implementation in this workspace.";
  return out.str();
}

DiscussionManager DiscussionManager::load(std::filesystem::path store_path,
                                          DiscussionProviderCommandConfig config,
                                          DiscussionTimestamp const now) {
  DiscussionStore store_value(std::move(store_path));
  std::vector<Discussion> raw = store_value.load();
  bool any_reconciled = false;
  for (Discussion& discussion : raw) {
    if (reconcile_discussion_restart(discussion, now)) {
      any_reconciled = true;
    }
  }
  std::uint64_t const next_seq = next_sequence_from_discussions(raw);
  DiscussionManager manager(std::move(store_value), std::move(raw), std::move(config), next_seq);
  if (any_reconciled) {
    manager.persist();
  }
  return manager;
}

DiscussionManager DiscussionManager::load_or_recover(std::filesystem::path store_path,
                                                     DiscussionProviderCommandConfig config,
                                                     DiscussionTimestamp const now) {
  try {
    return load(store_path, config, now);
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: failed to load discussion store (" << store_path.string()
              << "): " << error.what() << "; starting with empty discussions\n";
    std::error_code rename_error;
    std::filesystem::path backup = store_path;
    backup += ".corrupt";
    std::filesystem::rename(store_path, backup, rename_error);
    DiscussionManager recovered(DiscussionStore(std::move(store_path)), {}, std::move(config), 1U);
    recovered.set_status_notice("Recovered from unreadable discussions store");
    return recovered;
  }
}

DiscussionManager::DiscussionManager(DiscussionStore store_value,
                                     std::vector<Discussion> discussions_value,
                                     DiscussionProviderCommandConfig config_value,
                                     std::uint64_t const next_sequence_value)
    : store(std::move(store_value)),
      discussions(std::move(discussions_value)),
      provider_config(std::move(config_value)),
      worker(std::make_unique<DiscussionTurnWorker>()),
      next_sequence(next_sequence_value) {}

Discussion* DiscussionManager::find_mutable(DiscussionId const& id) {
  auto const it =
      std::ranges::find_if(discussions, [&id](Discussion const& item) { return item.id == id; });
  return it != discussions.end() ? &(*it) : nullptr;
}

Discussion const* DiscussionManager::find(DiscussionId const& id) const {
  auto const it =
      std::ranges::find_if(discussions, [&id](Discussion const& item) { return item.id == id; });
  return it != discussions.end() ? &(*it) : nullptr;
}

DiscussionId DiscussionManager::allocate_discussion_id() {
  return DiscussionId("disc-" + std::to_string(next_sequence++));
}

void DiscussionManager::persist() { store.save(discussions); }

bool DiscussionManager::maybe_dispatch_next(Discussion& discussion, DiscussionTimestamp const now) {
  std::optional<DiscussionDispatchPlan> const plan = next_discussion_dispatch(discussion);
  if (!plan.has_value()) {
    return false;
  }
  mark_turn_dispatched(discussion, *plan, now);
  Discussion snapshot = discussion;
  persist();
  worker->start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = discussion.id,
      .plan = *plan,
      .discussion_snapshot = std::move(snapshot),
      .config = provider_config,
  });
  return true;
}

DiscussionCreateOutcome DiscussionManager::create_and_start(
    std::string topic, DiscussionLocation location, std::vector<AgentProvider> participants,
    DiscussionTimestamp const now, std::optional<std::string> ledger_item_id) {
  notice.reset();
  std::string trimmed_topic = base::trim_ascii_whitespace(std::move(topic));
  if (trimmed_topic.empty()) {
    return {.error = "Discussion topic cannot be empty."};
  }
  if (location.workspace_path.empty() || !location.workspace_path.is_absolute()) {
    return {.error = "Discussion workspace must be an absolute directory path."};
  }
  if (participants.empty()) {
    participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX};
  }
  if (participants.size() != 2U || participants[0] == participants[1]) {
    return {.error = "Discussion requires two distinct participants."};
  }

  DiscussionId const id = allocate_discussion_id();
  Discussion created = create_discussion(
      DiscussionCreateRequest{
          .id = id,
          .topic = std::move(trimmed_topic),
          .location = std::move(location),
          .participants = std::move(participants),
      },
      now);
  if (ledger_item_id.has_value() && !ledger_item_id->empty()) {
    created.ledger_item_id = std::move(ledger_item_id);
  }
  discussions.push_back(std::move(created));
  Discussion& stored = discussions.back();
  if (!maybe_dispatch_next(stored, now)) {
    persist();
  }
  return {.id = id, .error = std::nullopt};
}

std::vector<DiscussionId> DiscussionManager::poll_completed_turns(DiscussionTimestamp const now) {
  std::vector<DiscussionTurnWorkerCompletion> completions = worker->take_completed();
  std::vector<DiscussionId> changed;
  for (DiscussionTurnWorkerCompletion& item : completions) {
    Discussion* const discussion = find_mutable(item.discussion_id);
    if (discussion == nullptr) {
      continue;
    }
    bool accepted = false;
    if (item.result.payload.has_value()) {
      accepted =
          apply_discussion_turn(*discussion,
                                DiscussionTurnCommitInput{
                                    .attempt_id = item.plan.attempt_id,
                                    .provider = item.plan.provider,
                                    .role = item.plan.role,
                                    .payload = std::move(*item.result.payload),
                                    .stderr_diagnostics = std::move(item.result.stderr_diagnostics),
                                    .tool_denial_detected = item.result.tool_denial_detected,
                                    .dispatched_nudge_sequence = item.plan.max_nudge_sequence,
                                },
                                now);
    } else if (item.result.failure.has_value()) {
      item.result.failure->attempt_id = item.plan.attempt_id;
      accepted = apply_discussion_turn_failure(*discussion, *item.result.failure, now);
    }

    if (!accepted) {
      continue;
    }

    if (std::ranges::find(changed, discussion->id) == changed.end()) {
      changed.push_back(discussion->id);
    }

    // Dispatch next turn in the burst if still active, otherwise persist settled boundary.
    if (!maybe_dispatch_next(*discussion, now)) {
      persist();
    }
  }
  return changed;
}

bool DiscussionManager::nudge(DiscussionId const& id, std::string message,
                              std::vector<std::string> const& answered_decision_ids,
                              DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  std::string trimmed = base::trim_ascii_whitespace(std::move(message));
  if (trimmed.empty() && answered_decision_ids.empty()) {
    return false;
  }
  if (trimmed.empty()) {
    trimmed = "Answered open user decisions.";
  }
  append_discussion_nudge(*discussion, std::move(trimmed), now, answered_decision_ids);
  if (!maybe_dispatch_next(*discussion, now)) {
    persist();
  }
  return true;
}

bool DiscussionManager::pause(DiscussionId const& id) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  pause_discussion(*discussion);
  persist();
  return true;
}

bool DiscussionManager::resume(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return false;
  }
  resume_discussion(*discussion, now);
  if (!maybe_dispatch_next(*discussion, now)) {
    persist();
  }
  return true;
}

bool DiscussionManager::cancel_active_turn(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  worker->cancel(id);
  cancel_active_discussion_turn(*discussion, now);
  persist();
  return true;
}

bool DiscussionManager::retry(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (!retry_discussion_turn(*discussion, now)) {
    return false;
  }
  if (!maybe_dispatch_next(*discussion, now)) {
    persist();
  }
  return true;
}

bool DiscussionManager::mark_seen(DiscussionId const& id, std::uint64_t const summary_revision,
                                  DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (!mark_discussion_seen(*discussion, summary_revision, now)) {
    return false;
  }
  persist();
  return true;
}

AgentArchiveOutcome DiscussionManager::request_archive(DiscussionId const& id,
                                                       DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr || discussion->state == AgentSessionState::ARCHIVED) {
    return AgentArchiveOutcome::NOT_FOUND;
  }
  if (discussion->state == AgentSessionState::WORKING) {
    pending_archive_id = id;
    return AgentArchiveOutcome::NEEDS_CONFIRMATION;
  }
  worker->cancel(id);
  archive_discussion(*discussion, now);
  if (open_id == id) {
    open_id.reset();
  }
  if (pending_archive_id == id) {
    pending_archive_id.reset();
  }
  persist();
  return AgentArchiveOutcome::ARCHIVED;
}

bool DiscussionManager::resolve_archive_confirmation(bool const confirmed,
                                                     DiscussionTimestamp const now) {
  if (!pending_archive_id.has_value()) {
    return false;
  }
  DiscussionId const target = *pending_archive_id;
  pending_archive_id.reset();
  if (!confirmed) {
    return true;
  }
  Discussion* const discussion = find_mutable(target);
  if (discussion == nullptr) {
    return true;
  }
  worker->cancel(target);
  archive_discussion(*discussion, now);
  if (open_id == target) {
    open_id.reset();
  }
  persist();
  return true;
}

std::size_t DiscussionManager::archive_tray(std::string_view const tray_key,
                                            DiscussionTimestamp const now) {
  std::size_t archived = 0U;
  for (Discussion& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED ||
        discussion.location.tray_key != tray_key) {
      continue;
    }
    worker->cancel(discussion.id);
    archive_discussion(discussion, now);
    if (open_id == discussion.id) {
      open_id.reset();
    }
    if (pending_archive_id == discussion.id) {
      pending_archive_id.reset();
    }
    ++archived;
  }
  if (archived > 0U) {
    persist();
  }
  return archived;
}

bool DiscussionManager::reopen_archived(DiscussionId const& id, DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  if (!reopen_archived_discussion(*discussion, now)) {
    return false;
  }
  persist();
  return true;
}

bool DiscussionManager::record_handoff(DiscussionId const& id, AgentProvider const provider,
                                       std::string approved_prompt, AgentSessionId session_id,
                                       DiscussionTimestamp const now) {
  Discussion* const discussion = find_mutable(id);
  if (discussion == nullptr) {
    return false;
  }
  discussion->bound_implementer_provider = provider;
  discussion->approved_handoff_prompt = std::move(approved_prompt);
  discussion->bound_implementer_session_id = std::move(session_id);
  discussion->last_activity_at = now;
  ++discussion->summary_revision;
  if (discussion->state == AgentSessionState::SEEN_IDLE) {
    discussion->last_seen_summary_revision = discussion->summary_revision;
  }
  persist();
  return true;
}

void DiscussionManager::set_open_discussion(std::optional<DiscussionId> id) {
  if (!id.has_value()) {
    open_id.reset();
    return;
  }
  if (find(*id) != nullptr) {
    open_id = std::move(id);
  }
}

std::vector<Discussion const*> DiscussionManager::active_discussions() const {
  std::vector<Discussion const*> out;
  for (Discussion const& discussion : discussions) {
    if (discussion.state != AgentSessionState::ARCHIVED) {
      out.push_back(&discussion);
    }
  }
  return out;
}

std::vector<Discussion const*> DiscussionManager::archived_discussions() const {
  std::vector<Discussion const*> out;
  for (Discussion const& discussion : discussions) {
    if (discussion.state == AgentSessionState::ARCHIVED) {
      out.push_back(&discussion);
    }
  }
  return out;
}

std::vector<Discussion const*> DiscussionManager::all_discussions() const {
  std::vector<Discussion const*> out;
  out.reserve(discussions.size());
  for (Discussion const& discussion : discussions) {
    out.push_back(&discussion);
  }
  return out;
}

void DiscussionManager::set_status_notice(std::string text) {
  if (text.empty()) {
    notice.reset();
  } else {
    notice = std::move(text);
  }
}

}  // namespace moe::parent
