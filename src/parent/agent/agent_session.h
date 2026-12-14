#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/agent/agent_session_id.h"
#include "src/parent/pane/pane_id.h"

namespace moe::parent {

class AgentSessionTimestamp {
 public:
  using Value = std::int64_t;

  explicit constexpr AgentSessionTimestamp(Value const milliseconds_since_epoch)
      : raw_value(milliseconds_since_epoch) {}

  [[nodiscard]] constexpr Value milliseconds_since_epoch() const noexcept { return raw_value; }

  [[nodiscard]] friend constexpr auto operator<=>(AgentSessionTimestamp const& lhs,
                                                  AgentSessionTimestamp const& rhs) = default;

 private:
  Value raw_value;
};

enum class AgentProvider : std::uint8_t {
  CODEX,
  CLAUDE_CODE,
  ANTIGRAVITY,
};

enum class AgentSessionState : std::uint8_t {
  NEEDS_ACTION,
  UNREAD_FINISHED,
  WORKING,
  SEEN_IDLE,
  CLOSED,
  ARCHIVED,
};

enum class AgentNeedsActionReason : std::uint8_t {
  PERMISSION,
  STRUCTURED_INPUT,
  AUTHENTICATION,
  RECOVERABLE_FAILURE,
  INTERRUPTED,
  STALE_INTEGRATION,
};

enum class AgentArchiveReason : std::uint8_t {
  EXPLICIT,
  TRAY_REMOVED,
  IDLE_EXPIRED,
};

enum class AgentResumeFailureReason : std::uint8_t {
  PROVIDER_HISTORY_UNAVAILABLE,
  WORKSPACE_UNAVAILABLE,
  PROVIDER_LAUNCH_FAILED,
};

enum class AgentPriorityDirection : std::uint8_t {
  UP,
  DOWN,
};

struct AgentSessionLocation {
  std::string tray_key;
  std::string tray_label;
  std::filesystem::path workspace_path;
  PaneId pane_id;

  [[nodiscard]] friend bool operator==(AgentSessionLocation const& lhs,
                                       AgentSessionLocation const& rhs) = default;
};

struct AgentSessionRegistration {
  AgentSessionId id;
  AgentProvider provider;
  std::optional<ProviderSessionId> provider_session_id;
  AgentSessionLocation location;
  std::optional<std::string> spawned_by = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::uint32_t spawn_depth = 0U;
};

struct AgentSession {
  AgentSessionId id;
  AgentProvider provider;
  std::optional<ProviderSessionId> provider_session_id;
  AgentSessionLocation location;
  AgentSessionState state;
  std::optional<AgentNeedsActionReason> needs_action_reason;
  std::optional<AgentArchiveReason> archive_reason;
  std::optional<AgentResumeFailureReason> resume_failure_reason;
  AgentSessionTimestamp state_entered_at;
  AgentSessionTimestamp last_activity_at;
  std::optional<std::string> prompt_snippet = std::nullopt;
  std::optional<std::string> spawned_by = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::uint32_t spawn_depth = 0U;
};

struct AgentAttentionCounts {
  std::size_t agents = 0U;
  std::size_t working = 0U;
  std::size_t action = 0U;
  std::size_t unread = 0U;

  [[nodiscard]] friend bool operator==(AgentAttentionCounts const& lhs,
                                       AgentAttentionCounts const& rhs) = default;
};

struct AgentIdleExpiry {
  AgentSessionTimestamp cutoff;
  AgentSessionTimestamp archived_at;
};

struct AgentStaleWorkingCheck {
  AgentSessionTimestamp cutoff;
  AgentSessionTimestamp detected_at;
};

struct AgentSessionRegistrySnapshot {
  std::vector<AgentSession> sessions;
  std::vector<AgentSessionId> priorities;
  std::uint64_t next_session_sequence = 1U;
};

[[nodiscard]] constexpr std::string_view agent_provider_display_name(
    AgentProvider const provider) noexcept {
  switch (provider) {
    case AgentProvider::CODEX:
      return "Codex";
    case AgentProvider::CLAUDE_CODE:
      return "Claude";
    case AgentProvider::ANTIGRAVITY:
      return "Agy";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view agent_provider_wire_name(
    AgentProvider const provider) noexcept {
  switch (provider) {
    case AgentProvider::CODEX:
      return "codex";
    case AgentProvider::CLAUDE_CODE:
      return "claude";
    case AgentProvider::ANTIGRAVITY:
      return "antigravity";
  }
  return "unknown";
}

[[nodiscard]] constexpr std::optional<AgentProvider> parse_agent_provider_wire_name(
    std::string_view const name) noexcept {
  if (name == "codex") {
    return AgentProvider::CODEX;
  }
  if (name == "claude" || name == "claude_code") {
    return AgentProvider::CLAUDE_CODE;
  }
  if (name == "antigravity" || name == "agy") {
    return AgentProvider::ANTIGRAVITY;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr std::string_view agent_state_label(AgentSessionState const state) noexcept {
  switch (state) {
    case AgentSessionState::NEEDS_ACTION:
      return "Action";
    case AgentSessionState::UNREAD_FINISHED:
      return "Unread";
    case AgentSessionState::WORKING:
      return "Working";
    case AgentSessionState::SEEN_IDLE:
      return "Idle";
    case AgentSessionState::CLOSED:
      return "Closed";
    case AgentSessionState::ARCHIVED:
      return "Archived";
  }
  return "Unknown";
}

[[nodiscard]] constexpr std::string_view agent_needs_action_reason_label(
    AgentNeedsActionReason const reason) noexcept {
  switch (reason) {
    case AgentNeedsActionReason::PERMISSION:
      return "Approval required";
    case AgentNeedsActionReason::STRUCTURED_INPUT:
      return "Input required";
    case AgentNeedsActionReason::AUTHENTICATION:
      return "Auth required";
    case AgentNeedsActionReason::RECOVERABLE_FAILURE:
      return "Needs recovery";
    case AgentNeedsActionReason::INTERRUPTED:
      return "Interrupted - resume required";
    case AgentNeedsActionReason::STALE_INTEGRATION:
      return "Stale - check session";
  }
  return "Action required";
}

}  // namespace moe::parent
