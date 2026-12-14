#pragma once

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace moe::parent {

enum class LedgerItemStatus : std::uint8_t {
  OPEN,
  IN_PROGRESS,
  DONE,
  ARCHIVED,
};

enum class LedgerDispatchMode : std::uint8_t {
  SINGLE_AGENT,
  MULTI_AGENT_DISCUSSION,
};

class LedgerItemId {
 public:
  explicit LedgerItemId(std::string value) : id(std::move(value)) {}

  [[nodiscard]] std::string const& value() const noexcept { return id; }
  [[nodiscard]] bool empty() const noexcept { return id.empty(); }

  [[nodiscard]] bool operator==(LedgerItemId const&) const = default;
  [[nodiscard]] auto operator<=>(LedgerItemId const&) const = default;

 private:
  std::string id;
};

[[nodiscard]] inline bool is_valid_ledger_item_id(std::string_view const value) noexcept {
  if (value.empty() || value.size() > 64U) {
    return false;
  }
  return std::ranges::all_of(value, [](char const c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_';
  });
}

inline constexpr std::string_view LEDGER_HUMAN_SCORER = "human";
inline constexpr std::size_t MAX_LEDGER_SCORER_BYTES = 64U;
inline constexpr std::size_t MAX_LEDGER_PRIORITY_SCORES = 32U;

class LedgerPriorityScore {
 public:
  static constexpr int MIN_VALUE = 0;
  static constexpr int MAX_VALUE = 100;

  [[nodiscard]] static constexpr std::optional<LedgerPriorityScore> from_int(
      int const value) noexcept {
    if (value < MIN_VALUE || value > MAX_VALUE) {
      return std::nullopt;
    }
    return LedgerPriorityScore(value);
  }

  [[nodiscard]] constexpr int value() const noexcept { return raw_value; }

  [[nodiscard]] friend constexpr bool operator==(LedgerPriorityScore const& lhs,
                                                 LedgerPriorityScore const& rhs) = default;
  [[nodiscard]] friend constexpr auto operator<=>(LedgerPriorityScore const& lhs,
                                                  LedgerPriorityScore const& rhs) = default;

 private:
  explicit constexpr LedgerPriorityScore(int const value) noexcept : raw_value(value) {}

  int raw_value;
};

struct LedgerPriorityScoreEntry {
  std::string scorer;
  LedgerPriorityScore score;

  [[nodiscard]] friend bool operator==(LedgerPriorityScoreEntry const& lhs,
                                       LedgerPriorityScoreEntry const& rhs) = default;
};

struct LedgerPrioritySummary {
  std::uint64_t sum = 0U;
  std::size_t count = 0U;

  [[nodiscard]] constexpr bool has_score() const noexcept { return count > 0U; }

  [[nodiscard]] constexpr double average() const noexcept {
    return count == 0U ? 0.0 : static_cast<double>(sum) / static_cast<double>(count);
  }

  [[nodiscard]] friend constexpr bool operator==(LedgerPrioritySummary const& lhs,
                                                 LedgerPrioritySummary const& rhs) = default;
};

[[nodiscard]] inline std::optional<std::string> normalize_ledger_priority_scorer(
    std::string_view const raw) {
  std::string normalized;
  normalized.reserve(std::min(raw.size(), MAX_LEDGER_SCORER_BYTES));
  bool previous_space = true;
  for (unsigned char const byte : raw) {
    if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
      if (!previous_space && !normalized.empty()) {
        normalized.push_back(' ');
        previous_space = true;
      }
      continue;
    }
    if (byte < 0x20U || byte == 0x7FU || byte == '=') {
      return std::nullopt;
    }
    if (byte >= 'A' && byte <= 'Z') {
      normalized.push_back(static_cast<char>(byte - 'A' + 'a'));
    } else {
      normalized.push_back(static_cast<char>(byte));
    }
    previous_space = false;
  }
  while (!normalized.empty() && normalized.back() == ' ') {
    normalized.pop_back();
  }
  if (normalized.size() > MAX_LEDGER_SCORER_BYTES) {
    std::size_t limit = MAX_LEDGER_SCORER_BYTES;
    while (limit > 0U && (static_cast<unsigned char>(normalized[limit]) & 0xC0U) == 0x80U) {
      --limit;
    }
    normalized.resize(limit);
    while (!normalized.empty() && normalized.back() == ' ') {
      normalized.pop_back();
    }
  }
  if (normalized.empty()) {
    return std::nullopt;
  }
  if (normalized == "user") {
    return std::string(LEDGER_HUMAN_SCORER);
  }
  return normalized;
}

[[nodiscard]] inline LedgerPrioritySummary summarize_ledger_priority(
    std::map<std::string, LedgerPriorityScore> const& scores) noexcept {
  LedgerPrioritySummary summary;
  for (auto const& [scorer, score] : scores) {
    static_cast<void>(scorer);
    summary.sum += static_cast<std::uint64_t>(score.value());
    ++summary.count;
  }
  return summary;
}

[[nodiscard]] inline std::string format_ledger_priority_score(
    LedgerPrioritySummary const& summary) {
  if (!summary.has_score()) {
    return {};
  }
  auto const count = static_cast<std::uint64_t>(summary.count);
  std::uint64_t const tenths = ((summary.sum * 10U) + (count / 2U)) / count;
  std::uint64_t const whole = tenths / 10U;
  std::uint64_t const frac = tenths % 10U;
  if (frac == 0U) {
    return std::to_string(whole);
  }
  return std::to_string(whole) + "." + std::to_string(frac);
}

[[nodiscard]] inline std::vector<LedgerPriorityScoreEntry> ordered_ledger_priority_scores(
    std::map<std::string, LedgerPriorityScore> const& scores) {
  std::vector<LedgerPriorityScoreEntry> ordered;
  ordered.reserve(scores.size());
  if (auto const human_it = scores.find(std::string(LEDGER_HUMAN_SCORER));
      human_it != scores.end()) {
    ordered.push_back(LedgerPriorityScoreEntry{
        .scorer = human_it->first,
        .score = human_it->second,
    });
  }
  for (auto const& [scorer, score] : scores) {
    if (scorer == LEDGER_HUMAN_SCORER) {
      continue;
    }
    ordered.push_back(LedgerPriorityScoreEntry{
        .scorer = scorer,
        .score = score,
    });
  }
  return ordered;
}

struct LedgerItem {
  LedgerItemId id;
  std::string title;
  std::string details;
  std::string repository_root;
  std::string suggested_branch;
  std::vector<std::string> tags;
  std::string created_by;
  LedgerItemStatus status = LedgerItemStatus::OPEN;
  std::int64_t created_at_ms = 0;
  std::int64_t updated_at_ms = 0;
  std::optional<std::int64_t> dispatched_at_ms = std::nullopt;
  std::optional<LedgerDispatchMode> dispatch_mode = std::nullopt;
  std::optional<std::string> dispatched_provider = std::nullopt;
  std::optional<std::string> linked_tray_key = std::nullopt;
  std::optional<std::string> linked_session_id = std::nullopt;
  std::optional<std::string> linked_discussion_id = std::nullopt;
  std::map<std::string, LedgerPriorityScore> priority_scores;
};

struct LedgerCounts {
  std::size_t open = 0U;
  std::size_t in_progress = 0U;
  std::size_t done = 0U;
  std::size_t archived = 0U;

  [[nodiscard]] std::size_t total() const noexcept { return open + in_progress + done + archived; }

  [[nodiscard]] bool operator==(LedgerCounts const&) const = default;
};

struct LedgerAddRequest {
  std::string title;
  std::string details;
  std::string repository_root;
  std::string suggested_branch;
  std::vector<std::string> tags;
  std::string created_by;
  std::vector<LedgerPriorityScoreEntry> priority_scores;
};

struct LedgerUpdateRequest {
  LedgerItemId id;
  std::optional<std::string> title = std::nullopt;
  std::optional<std::string> details = std::nullopt;
  std::optional<std::string> repository_root = std::nullopt;
  std::optional<std::string> suggested_branch = std::nullopt;
  std::optional<std::vector<std::string>> tags = std::nullopt;
  std::optional<LedgerItemStatus> status = std::nullopt;
  std::vector<LedgerPriorityScoreEntry> set_priority_scores;
  std::vector<std::string> clear_priority_scores;
};

struct LedgerDispatchRecord {
  LedgerItemId id;
  LedgerDispatchMode mode = LedgerDispatchMode::SINGLE_AGENT;
  std::string provider;
  std::optional<std::string> tray_key = std::nullopt;
  std::optional<std::string> session_id = std::nullopt;
  std::optional<std::string> discussion_id = std::nullopt;
};

struct LedgerMutationResult {
  bool ok = false;
  std::optional<LedgerItem> item = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

[[nodiscard]] constexpr std::string_view ledger_status_wire_name(
    LedgerItemStatus const status) noexcept {
  switch (status) {
    case LedgerItemStatus::OPEN:
      return "open";
    case LedgerItemStatus::IN_PROGRESS:
      return "in_progress";
    case LedgerItemStatus::DONE:
      return "done";
    case LedgerItemStatus::ARCHIVED:
      return "archived";
  }
  return "open";
}

[[nodiscard]] constexpr std::string_view ledger_status_display_label(
    LedgerItemStatus const status) noexcept {
  switch (status) {
    case LedgerItemStatus::OPEN:
      return "Open";
    case LedgerItemStatus::IN_PROGRESS:
      return "In Progress";
    case LedgerItemStatus::DONE:
      return "Done";
    case LedgerItemStatus::ARCHIVED:
      return "Archived";
  }
  return "Open";
}

[[nodiscard]] constexpr std::optional<LedgerItemStatus> parse_ledger_item_status(
    std::string_view const name) noexcept {
  if (name == "open") {
    return LedgerItemStatus::OPEN;
  }
  if (name == "in_progress" || name == "inProgress" || name == "in-progress" || name == "active") {
    return LedgerItemStatus::IN_PROGRESS;
  }
  if (name == "done" || name == "completed") {
    return LedgerItemStatus::DONE;
  }
  if (name == "archived") {
    return LedgerItemStatus::ARCHIVED;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr std::string_view ledger_dispatch_mode_wire_name(
    LedgerDispatchMode const mode) noexcept {
  switch (mode) {
    case LedgerDispatchMode::SINGLE_AGENT:
      return "agent";
    case LedgerDispatchMode::MULTI_AGENT_DISCUSSION:
      return "discussion";
  }
  return "agent";
}

[[nodiscard]] constexpr std::optional<LedgerDispatchMode> parse_ledger_dispatch_mode(
    std::string_view const name) noexcept {
  if (name.empty() || name == "single" || name == "agent" || name == "single_agent" ||
      name == "singleAgent") {
    return LedgerDispatchMode::SINGLE_AGENT;
  }
  if (name == "discussion" || name == "multi_agent" || name == "multiAgent" ||
      name == "multi_agent_discussion") {
    return LedgerDispatchMode::MULTI_AGENT_DISCUSSION;
  }
  return std::nullopt;
}

}  // namespace moe::parent
