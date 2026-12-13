#pragma once

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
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
};

struct LedgerUpdateRequest {
  LedgerItemId id;
  std::optional<std::string> title = std::nullopt;
  std::optional<std::string> details = std::nullopt;
  std::optional<std::string> repository_root = std::nullopt;
  std::optional<std::string> suggested_branch = std::nullopt;
  std::optional<std::vector<std::string>> tags = std::nullopt;
  std::optional<LedgerItemStatus> status = std::nullopt;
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
