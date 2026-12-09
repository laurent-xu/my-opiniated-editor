#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/status/parent_overlay_kind.h"
#include "src/parent/tray/tray_id.h"

namespace moe::parent {

enum class ParentPaneMode : std::uint8_t {
  NONE,
  SELECTION,
  MOVE_TARGET,
  MOVE_DROP,
  SWAP_TARGET,
  CLOSE_CONFIRM,
};

struct WorktreeOverlayControls {
  bool can_clear;
  bool can_remove;
  bool confirming;
  bool editing;
  bool running;
};

struct AgentQueueStatusItem {
  std::string id;
  AgentProvider provider;
  AgentSessionState state;
  std::optional<AgentNeedsActionReason> needs_action_reason;
  std::optional<std::size_t> priority_rank;
  std::string tray_key;
  std::string tray_label;
  PaneId pane_id;
  std::string age_label;
  bool resumable = false;
  std::optional<std::string> prompt_snippet = std::nullopt;
};

struct AgentQueueStatus {
  bool side_pane_open = false;
  AgentAttentionCounts counts;
  std::size_t archived_count = 0U;
  std::optional<std::string> notice;
  std::optional<std::string> pending_archive_session_id;
  std::optional<std::string> picker_view;
  std::vector<AgentQueueStatusItem> sessions;
};

struct ParentStatus {
  bool command_mode;
  TrayId active_tray;
  ParentOverlayKind overlay;
  std::optional<int> worktree_overlay_start_row = std::nullopt;
  std::optional<WorktreeOverlayControls> worktree_overlay_controls = std::nullopt;
  ParentPaneMode pane_mode;
  std::size_t pane_selected_nodes;
  std::optional<AgentQueueStatus> agent_queue = std::nullopt;
};

}  // namespace moe::parent
