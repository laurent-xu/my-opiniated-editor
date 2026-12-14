#include "src/parent/ledger/ledger_manager.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/base/ascii_whitespace.h"
#include "src/parent/ledger/ledger_wire.pb.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_TITLE_BYTES = 2400U;
constexpr std::size_t MAX_DETAILS_BYTES = 65536U;
constexpr std::size_t MAX_TAGS_PER_ITEM = 16U;
constexpr std::size_t MAX_TAG_BYTES = 48U;
constexpr std::size_t MAX_BRANCH_SLUG_BYTES = 48U;

void truncate_utf8_in_place(std::string& value, std::size_t const max_bytes) {
  if (value.size() <= max_bytes) {
    return;
  }
  std::size_t limit = max_bytes;
  while (limit > 0U && (static_cast<unsigned char>(value[limit]) & 0xC0U) == 0x80U) {
    --limit;
  }
  value.resize(limit);
}

std::string normalize_single_line(std::string_view const input) {
  std::string const trimmed = base::trim_ascii_whitespace(std::string(input));
  std::string collapsed;
  collapsed.reserve(trimmed.size());
  bool previous_space = false;
  for (char const c : trimmed) {
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
      if (!previous_space) {
        collapsed.push_back(' ');
        previous_space = true;
      }
      continue;
    }
    collapsed.push_back(c);
    previous_space = false;
  }
  return collapsed;
}

std::vector<std::string> normalize_tags(std::vector<std::string> const& raw_tags) {
  std::vector<std::string> result;
  std::set<std::string> seen;
  for (std::string const& raw : raw_tags) {
    if (result.size() >= MAX_TAGS_PER_ITEM) {
      break;
    }
    std::string cleaned = normalize_single_line(raw);
    if (cleaned.empty()) {
      continue;
    }
    truncate_utf8_in_place(cleaned, MAX_TAG_BYTES);
    if (seen.insert(cleaned).second) {
      result.push_back(std::move(cleaned));
    }
  }
  return result;
}

std::string normalize_repo_path(std::string_view const raw_path) {
  std::string const trimmed = base::trim_ascii_whitespace(std::string(raw_path));
  if (trimmed.empty()) {
    return {};
  }
  std::error_code error;
  std::filesystem::path const canonical = std::filesystem::weakly_canonical(trimmed, error);
  return error == std::error_code{} ? canonical.string() : trimmed;
}

std::string slugify_for_branch(std::string_view const text) {
  std::string slug;
  slug.reserve(std::min(text.size(), MAX_BRANCH_SLUG_BYTES));
  bool previous_dash = true;
  for (unsigned char const raw : text) {
    if (slug.size() >= MAX_BRANCH_SLUG_BYTES) {
      break;
    }
    if (std::isalnum(raw) != 0) {
      slug.push_back(static_cast<char>(std::tolower(raw)));
      previous_dash = false;
    } else if (!previous_dash && !slug.empty()) {
      slug.push_back('-');
      previous_dash = true;
    }
  }
  while (!slug.empty() && slug.back() == '-') {
    slug.pop_back();
  }
  return slug;
}

int status_sort_rank(LedgerItemStatus const status) noexcept {
  switch (status) {
    case LedgerItemStatus::IN_PROGRESS:
      return 0;
    case LedgerItemStatus::OPEN:
      return 1;
    case LedgerItemStatus::DONE:
      return 2;
    case LedgerItemStatus::ARCHIVED:
      return 3;
  }
  return 4;
}

std::optional<std::string> apply_priority_score_mutations(
    std::map<std::string, LedgerPriorityScore>& scores,
    std::vector<LedgerPriorityScoreEntry> const& set_entries,
    std::vector<std::string> const& clear_scorers) {
  std::map<std::string, LedgerPriorityScore> next = scores;
  for (std::string const& raw_scorer : clear_scorers) {
    std::optional<std::string> const normalized = normalize_ledger_priority_scorer(raw_scorer);
    if (!normalized.has_value()) {
      return "Priority scorer name must not be empty or contain invalid characters";
    }
    next.erase(*normalized);
  }
  for (LedgerPriorityScoreEntry const& entry : set_entries) {
    std::optional<std::string> const normalized = normalize_ledger_priority_scorer(entry.scorer);
    if (!normalized.has_value()) {
      return "Priority scorer name must not be empty or contain invalid characters";
    }
    if (!next.contains(*normalized) && next.size() >= MAX_LEDGER_PRIORITY_SCORES) {
      return "Ledger item exceeds maximum of " + std::to_string(MAX_LEDGER_PRIORITY_SCORES) +
             " priority scores";
    }
    next.insert_or_assign(*normalized, entry.score);
  }
  scores = std::move(next);
  return std::nullopt;
}

void fill_wire_item(ledger_wire::LedgerItemWire* const out, LedgerItem const& item) {
  out->set_id(item.id.value());
  out->set_title(item.title);
  out->set_details(item.details);
  out->set_repository_root(item.repository_root);
  out->set_suggested_branch(item.suggested_branch);
  out->set_auto_branch(suggest_ledger_branch_name(item));
  for (std::string const& tag : item.tags) {
    out->add_tags(tag);
  }
  out->set_created_by(item.created_by);
  out->set_status(std::string(ledger_status_wire_name(item.status)));
  out->set_status_label(std::string(ledger_status_display_label(item.status)));
  out->set_created_at_ms(item.created_at_ms);
  out->set_updated_at_ms(item.updated_at_ms);
  if (item.dispatched_at_ms.has_value()) {
    out->set_dispatched_at_ms(*item.dispatched_at_ms);
  }
  if (item.dispatch_mode.has_value()) {
    out->set_dispatch_mode(std::string(ledger_dispatch_mode_wire_name(*item.dispatch_mode)));
  }
  if (item.dispatched_provider.has_value()) {
    out->set_dispatched_provider(*item.dispatched_provider);
  }
  if (item.linked_tray_key.has_value()) {
    out->set_linked_tray_key(*item.linked_tray_key);
  }
  if (item.linked_session_id.has_value()) {
    out->set_linked_session_id(*item.linked_session_id);
  }
  if (item.linked_discussion_id.has_value()) {
    out->set_linked_discussion_id(*item.linked_discussion_id);
  }
  out->set_dispatch_prompt(build_ledger_dispatch_prompt(item));
  for (LedgerPriorityScoreEntry const& entry :
       ordered_ledger_priority_scores(item.priority_scores)) {
    ledger_wire::LedgerPriorityScoreWire* const score_wire = out->add_priority_scores();
    score_wire->set_scorer(entry.scorer);
    score_wire->set_score(entry.score.value());
  }
  if (LedgerPrioritySummary const summary = summarize_ledger_priority(item.priority_scores);
      summary.has_score()) {
    out->set_priority_score(summary.average());
  }
}

}  // namespace

std::int64_t current_ledger_timestamp_ms() {
  auto const now = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

std::string suggest_ledger_branch_name(LedgerItem const& item) {
  std::string explicit_branch = normalize_single_line(item.suggested_branch);
  if (!explicit_branch.empty()) {
    return explicit_branch;
  }
  std::string const slug = slugify_for_branch(item.title);
  if (!slug.empty()) {
    return "feat/" + slug;
  }
  return "feat/ledger-" + item.id.value();
}

std::string build_ledger_dispatch_prompt(LedgerItem const& item) {
  std::string prompt;
  prompt.append("Work on ledger item ");
  prompt.append(item.id.value());
  prompt.append(": ");
  prompt.append(item.title);
  if (!item.details.empty()) {
    prompt.append("\n\nDetails:\n");
    prompt.append(item.details);
  }
  prompt.append("\n\nWhen this work is complete, mark the item done with:\n");
  prompt.append("  moe ledger done ");
  prompt.append(item.id.value());
  return prompt;
}

std::optional<std::string> serialize_ledger_item_json(LedgerItem const& item) {
  ledger_wire::LedgerItemWire wire;
  fill_wire_item(&wire, item);
  google::protobuf::json::PrintOptions options;
  options.always_print_fields_with_no_presence = true;
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(wire, &json, options).ok()) {
    return std::nullopt;
  }
  return json;
}

std::optional<std::string> serialize_ledger_snapshot_json(std::uint64_t const revision,
                                                          LedgerCounts const& counts,
                                                          std::vector<LedgerItem> const& items) {
  ledger_wire::LedgerSnapshotEvent wire;
  wire.set_event("ledgerSnapshot");
  wire.set_revision(revision);
  wire.mutable_counts()->set_open(static_cast<std::uint32_t>(counts.open));
  wire.mutable_counts()->set_in_progress(static_cast<std::uint32_t>(counts.in_progress));
  wire.mutable_counts()->set_done(static_cast<std::uint32_t>(counts.done));
  wire.mutable_counts()->set_archived(static_cast<std::uint32_t>(counts.archived));
  for (LedgerItem const& item : items) {
    fill_wire_item(wire.add_items(), item);
  }
  google::protobuf::json::PrintOptions options;
  options.always_print_fields_with_no_presence = true;
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(wire, &json, options).ok()) {
    return std::nullopt;
  }
  return json;
}

LedgerManager LedgerManager::load(std::filesystem::path directory) {
  LedgerStore store(std::move(directory));
  LedgerStore::ScopedLock const lock = store.lock_shared();
  LedgerStoreSnapshot loaded = store.load();
  LedgerStoreSignature const sig = store.signature();
  LedgerManager manager(std::move(store), std::move(loaded), sig);
  manager.sort_items();
  return manager;
}

LedgerManager LedgerManager::load_or_recover(std::filesystem::path directory) {
  try {
    return load(directory);
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: failed to load ledger (" << directory.string()
              << "): " << error.what() << "; starting with an empty ledger\n";
    LedgerStore store(std::move(directory));
    std::error_code rename_error;
    std::filesystem::path backup = store.index_path();
    backup += ".corrupt";
    std::filesystem::rename(store.index_path(), backup, rename_error);
    LedgerManager recovered(std::move(store), LedgerStoreSnapshot{}, LedgerStoreSignature{});
    recovered.set_notice("Recovered from unreadable ledger state");
    return recovered;
  }
}

LedgerManager::LedgerManager(LedgerStore store_value, LedgerStoreSnapshot snapshot_value,
                             LedgerStoreSignature const signature_value)
    : ledger_store(std::move(store_value)),
      snapshot(std::move(snapshot_value)),
      last_signature(signature_value) {}

void LedgerManager::reload_locked() {
  LedgerStoreSignature const current_sig = ledger_store.signature();
  if (current_sig == last_signature) {
    return;
  }
  try {
    snapshot = ledger_store.load();
    last_signature = current_sig;
    sort_items();
  } catch (std::exception const& error) {
    // Keep existing in-memory state if disk reload temporarily fails.
    std::cerr << "workspace_parent: failed to reload ledger: " << error.what() << '\n';
  }
}

void LedgerManager::persist_locked() {
  ++snapshot.revision;
  sort_items();
  ledger_store.save(snapshot);
  last_signature = ledger_store.signature();
}

void LedgerManager::sort_items() {
  std::ranges::stable_sort(snapshot.items, [](LedgerItem const& lhs, LedgerItem const& rhs) {
    int const lhs_rank = status_sort_rank(lhs.status);
    int const rhs_rank = status_sort_rank(rhs.status);
    if (lhs_rank != rhs_rank) {
      return lhs_rank < rhs_rank;
    }
    LedgerPrioritySummary const lhs_priority = summarize_ledger_priority(lhs.priority_scores);
    LedgerPrioritySummary const rhs_priority = summarize_ledger_priority(rhs.priority_scores);
    if (lhs_priority.has_score() != rhs_priority.has_score()) {
      return lhs_priority.has_score();
    }
    if (lhs_priority.has_score()) {
      std::uint64_t const lhs_weighted =
          lhs_priority.sum * static_cast<std::uint64_t>(rhs_priority.count);
      std::uint64_t const rhs_weighted =
          rhs_priority.sum * static_cast<std::uint64_t>(lhs_priority.count);
      if (lhs_weighted != rhs_weighted) {
        return lhs_weighted > rhs_weighted;
      }
    }
    if (lhs.updated_at_ms != rhs.updated_at_ms) {
      return lhs.updated_at_ms > rhs.updated_at_ms;
    }
    return lhs.id.value() > rhs.id.value();
  });
}

bool LedgerManager::reload_if_changed() {
  LedgerStoreSignature const current_sig = ledger_store.signature();
  if (current_sig == last_signature) {
    return false;
  }
  LedgerStore::ScopedLock const lock = ledger_store.lock_shared();
  LedgerStoreSignature const locked_sig = ledger_store.signature();
  if (locked_sig == last_signature) {
    return false;
  }
  try {
    snapshot = ledger_store.load();
    last_signature = locked_sig;
    sort_items();
    return true;
  } catch (std::exception const&) {
    return false;
  }
}

LedgerMutationResult LedgerManager::add(LedgerAddRequest const& request,
                                        std::int64_t const now_ms) {
  std::string title = normalize_single_line(request.title);
  if (title.empty()) {
    return {.ok = false, .item = std::nullopt, .error = "Ledger item title must not be empty"};
  }
  truncate_utf8_in_place(title, MAX_TITLE_BYTES);
  std::string details = base::trim_ascii_whitespace(request.details);
  if (details.size() > MAX_DETAILS_BYTES) {
    return {.ok = false, .item = std::nullopt, .error = "Ledger item details exceed 64 KiB limit"};
  }
  std::map<std::string, LedgerPriorityScore> priority_scores;
  if (std::optional<std::string> const score_error =
          apply_priority_score_mutations(priority_scores, request.priority_scores, {});
      score_error.has_value()) {
    return {.ok = false, .item = std::nullopt, .error = score_error};
  }

  LedgerStore::ScopedLock const lock = ledger_store.lock_exclusive();
  reload_locked();

  LedgerItemId const id("ldg-" + std::to_string(snapshot.next_item_id++));
  std::string author = normalize_single_line(request.created_by);
  if (author.empty()) {
    author = "user";
  }
  LedgerItem item{
      .id = id,
      .title = std::move(title),
      .details = std::move(details),
      .repository_root = normalize_repo_path(request.repository_root),
      .suggested_branch = normalize_single_line(request.suggested_branch),
      .tags = normalize_tags(request.tags),
      .created_by = std::move(author),
      .status = LedgerItemStatus::OPEN,
      .created_at_ms = now_ms,
      .updated_at_ms = now_ms,
      .dispatched_at_ms = std::nullopt,
      .dispatch_mode = std::nullopt,
      .dispatched_provider = std::nullopt,
      .linked_tray_key = std::nullopt,
      .linked_session_id = std::nullopt,
      .linked_discussion_id = std::nullopt,
      .priority_scores = std::move(priority_scores),
  };
  snapshot.items.push_back(item);
  persist_locked();
  return {.ok = true, .item = std::move(item), .error = std::nullopt};
}

LedgerMutationResult LedgerManager::update(LedgerUpdateRequest const& request,
                                           std::int64_t const now_ms) {
  if (!is_valid_ledger_item_id(request.id.value())) {
    return {.ok = false, .item = std::nullopt, .error = "Invalid ledger item ID"};
  }
  if (request.details.has_value() && request.details->size() > MAX_DETAILS_BYTES) {
    return {.ok = false, .item = std::nullopt, .error = "Ledger item details exceed 64 KiB limit"};
  }

  LedgerStore::ScopedLock const lock = ledger_store.lock_exclusive();
  reload_locked();

  auto const it = std::ranges::find_if(
      snapshot.items, [&](LedgerItem const& item) { return item.id == request.id; });
  if (it == snapshot.items.end()) {
    return {.ok = false, .item = std::nullopt, .error = "Ledger item not found"};
  }

  std::optional<std::string> validated_title;
  if (request.title.has_value()) {
    std::string title = normalize_single_line(*request.title);
    if (title.empty()) {
      return {.ok = false, .item = std::nullopt, .error = "Ledger item title must not be empty"};
    }
    truncate_utf8_in_place(title, MAX_TITLE_BYTES);
    validated_title = std::move(title);
  }

  std::map<std::string, LedgerPriorityScore> next_scores = it->priority_scores;
  if (!request.set_priority_scores.empty() || !request.clear_priority_scores.empty()) {
    if (std::optional<std::string> const score_error = apply_priority_score_mutations(
            next_scores, request.set_priority_scores, request.clear_priority_scores);
        score_error.has_value()) {
      return {.ok = false, .item = std::nullopt, .error = score_error};
    }
  }

  if (validated_title.has_value()) {
    it->title = std::move(*validated_title);
  }
  if (request.details.has_value()) {
    it->details = base::trim_ascii_whitespace(*request.details);
  }
  if (request.repository_root.has_value()) {
    it->repository_root = normalize_repo_path(*request.repository_root);
  }
  if (request.suggested_branch.has_value()) {
    it->suggested_branch = normalize_single_line(*request.suggested_branch);
  }
  if (request.tags.has_value()) {
    it->tags = normalize_tags(*request.tags);
  }
  if (request.status.has_value()) {
    it->status = *request.status;
  }
  if (!request.set_priority_scores.empty() || !request.clear_priority_scores.empty()) {
    it->priority_scores = std::move(next_scores);
  }
  it->updated_at_ms = now_ms;
  LedgerItem updated = *it;
  persist_locked();
  return {.ok = true, .item = std::move(updated), .error = std::nullopt};
}

LedgerMutationResult LedgerManager::set_status(LedgerItemId const& id,
                                               LedgerItemStatus const status,
                                               std::int64_t const now_ms) {
  return update(
      LedgerUpdateRequest{
          .id = id,
          .status = status,
          .set_priority_scores = {},
          .clear_priority_scores = {},
      },
      now_ms);
}

LedgerMutationResult LedgerManager::set_priority_score(LedgerItemId const& id,
                                                       std::string_view const scorer,
                                                       LedgerPriorityScore const score,
                                                       std::int64_t const now_ms) {
  return update(
      LedgerUpdateRequest{
          .id = id,
          .set_priority_scores = {LedgerPriorityScoreEntry{.scorer = std::string(scorer),
                                                           .score = score}},
          .clear_priority_scores = {},
      },
      now_ms);
}

LedgerMutationResult LedgerManager::clear_priority_score(LedgerItemId const& id,
                                                         std::string_view const scorer,
                                                         std::int64_t const now_ms) {
  return update(
      LedgerUpdateRequest{
          .id = id,
          .set_priority_scores = {},
          .clear_priority_scores = {std::string(scorer)},
      },
      now_ms);
}

LedgerMutationResult LedgerManager::record_dispatch(LedgerDispatchRecord const& dispatch,
                                                    std::int64_t const now_ms) {
  if (!is_valid_ledger_item_id(dispatch.id.value())) {
    return {.ok = false, .item = std::nullopt, .error = "Invalid ledger item ID"};
  }
  LedgerStore::ScopedLock const lock = ledger_store.lock_exclusive();
  reload_locked();

  auto const it = std::ranges::find_if(
      snapshot.items, [&](LedgerItem const& item) { return item.id == dispatch.id; });
  if (it == snapshot.items.end()) {
    return {.ok = false, .item = std::nullopt, .error = "Ledger item not found"};
  }
  it->status = LedgerItemStatus::IN_PROGRESS;
  it->dispatched_at_ms = now_ms;
  it->updated_at_ms = now_ms;
  it->dispatch_mode = dispatch.mode;
  if (!dispatch.provider.empty()) {
    it->dispatched_provider = dispatch.provider;
  }
  if (dispatch.tray_key.has_value() && !dispatch.tray_key->empty()) {
    it->linked_tray_key = *dispatch.tray_key;
  }
  if (dispatch.mode == LedgerDispatchMode::SINGLE_AGENT) {
    it->linked_discussion_id.reset();
    if (dispatch.session_id.has_value() && !dispatch.session_id->empty()) {
      it->linked_session_id = *dispatch.session_id;
    } else {
      it->linked_session_id.reset();
    }
  } else if (dispatch.mode == LedgerDispatchMode::MULTI_AGENT_DISCUSSION) {
    if (dispatch.discussion_id.has_value() && !dispatch.discussion_id->empty()) {
      it->linked_discussion_id = *dispatch.discussion_id;
    } else {
      it->linked_discussion_id.reset();
    }
    if (dispatch.session_id.has_value() && !dispatch.session_id->empty()) {
      it->linked_session_id = *dispatch.session_id;
    } else {
      it->linked_session_id.reset();
    }
  } else {
    if (dispatch.session_id.has_value() && !dispatch.session_id->empty()) {
      it->linked_session_id = *dispatch.session_id;
    }
    if (dispatch.discussion_id.has_value() && !dispatch.discussion_id->empty()) {
      it->linked_discussion_id = *dispatch.discussion_id;
    }
  }
  LedgerItem updated = *it;
  persist_locked();
  return {.ok = true, .item = std::move(updated), .error = std::nullopt};
}

bool LedgerManager::remove(LedgerItemId const& id) {
  if (!is_valid_ledger_item_id(id.value())) {
    return false;
  }
  LedgerStore::ScopedLock const lock = ledger_store.lock_exclusive();
  reload_locked();
  std::size_t const erased =
      std::erase_if(snapshot.items, [&](LedgerItem const& item) { return item.id == id; });
  if (erased == 0U) {
    return false;
  }
  persist_locked();
  return true;
}

LedgerItem const* LedgerManager::find(LedgerItemId const& id) const {
  auto const it =
      std::ranges::find_if(snapshot.items, [&](LedgerItem const& item) { return item.id == id; });
  return it == snapshot.items.end() ? nullptr : &(*it);
}

std::vector<LedgerItem> LedgerManager::filter(
    std::optional<LedgerItemStatus> const status,
    std::optional<std::string_view> const repository_root) const {
  std::string const normalized_repo =
      repository_root.has_value() ? normalize_repo_path(*repository_root) : std::string{};
  std::vector<LedgerItem> result;
  for (LedgerItem const& item : snapshot.items) {
    if (status.has_value() && item.status != *status) {
      continue;
    }
    if (repository_root.has_value() && !normalized_repo.empty() &&
        item.repository_root != normalized_repo) {
      continue;
    }
    result.push_back(item);
  }
  return result;
}

LedgerCounts LedgerManager::counts() const {
  LedgerCounts result;
  for (LedgerItem const& item : snapshot.items) {
    switch (item.status) {
      case LedgerItemStatus::OPEN:
        ++result.open;
        break;
      case LedgerItemStatus::IN_PROGRESS:
        ++result.in_progress;
        break;
      case LedgerItemStatus::DONE:
        ++result.done;
        break;
      case LedgerItemStatus::ARCHIVED:
        ++result.archived;
        break;
    }
  }
  return result;
}

bool LedgerManager::toggle_side_pane() noexcept {
  side_pane_visible = !side_pane_visible;
  return side_pane_visible;
}

void LedgerManager::set_side_pane_open(bool const open) noexcept { side_pane_visible = open; }

void LedgerManager::set_notice(std::string text) {
  if (text.empty()) {
    status_notice.reset();
    return;
  }
  status_notice = std::move(text);
}

void LedgerManager::clear_notice() noexcept { status_notice.reset(); }

}  // namespace moe::parent
