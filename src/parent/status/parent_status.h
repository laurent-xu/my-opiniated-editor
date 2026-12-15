#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/status/host_resources.h"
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

struct DiscussionQueueStatusSummary {
  std::string topic;
  std::string mode;
  std::optional<std::string> manager_provider = std::nullopt;
  std::optional<std::string> manager_provider_label = std::nullopt;
  std::string resolution_status;
  std::string resolution_label;
  std::optional<std::string> reason = std::nullopt;
  std::uint32_t turn_count = 0U;
  std::uint32_t burst_number = 0U;
  std::uint64_t summary_revision = 0U;
  std::string workspace_path;
  bool is_git_repository = true;
  bool paused = false;
  std::size_t open_decision_count = 0U;
  std::vector<std::string> participants;
  std::vector<std::string> participant_labels;
  std::optional<std::string> bound_implementer_session_id = std::nullopt;
  std::optional<std::string> bound_implementer_provider = std::nullopt;
};

struct AgentQueueStatusItem {
  std::string id;
  AgentProvider provider = AgentProvider::CODEX;
  AgentSessionState state = AgentSessionState::SEEN_IDLE;
  std::optional<AgentNeedsActionReason> needs_action_reason = std::nullopt;
  std::optional<std::size_t> priority_rank = std::nullopt;
  std::string tray_key;
  std::string tray_label;
  std::optional<PaneId> pane_id = std::nullopt;
  std::string age_label;
  bool resumable = false;
  std::optional<std::string> prompt_snippet = std::nullopt;
  std::optional<std::string> spawned_by = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::optional<DiscussionQueueStatusSummary> discussion = std::nullopt;
};

struct AgentQueueStatus {
  bool side_pane_open = false;
  AgentAttentionCounts counts;
  std::size_t archived_count = 0U;
  std::optional<std::string> notice = std::nullopt;
  std::optional<std::string> pending_archive_session_id = std::nullopt;
  std::optional<std::uint64_t> pending_archive_session_generation = std::nullopt;
  std::optional<std::string> picker_view = std::nullopt;
  std::optional<std::string> picker_mode = std::nullopt;
  std::vector<AgentQueueStatusItem> sessions;
  bool sessions_truncated = false;
  std::optional<std::string> open_discussion_id = std::nullopt;
  std::optional<std::string> pending_archive_discussion_id = std::nullopt;
  std::optional<std::uint64_t> pending_archive_discussion_generation = std::nullopt;
  std::optional<std::string> pending_archive_discussion_topic = std::nullopt;
  std::size_t archived_discussions_count = 0U;
  std::optional<std::string> active_workspace_path = std::nullopt;
  std::optional<bool> active_workspace_is_git = std::nullopt;
};

struct ClipboardStatus {
  std::size_t short_count = 0U;
  std::size_t long_count = 0U;
  std::size_t long_total_bytes = 0U;
  std::optional<std::string> picker_view;
  std::optional<std::string> notice;
};

struct FileSearchSidePaneStatus {
  bool open = false;
  std::string folder;
  bool folder_overridden = false;
  std::string file_query;
  bool file_regex = false;
  std::string content_query;
  bool content_regex = false;
  bool searching = false;
  std::optional<std::string> error;
  std::optional<std::string> notice;
};

struct LedgerSidePaneStatus {
  bool open = false;
  std::size_t open_count = 0U;
  std::size_t in_progress_count = 0U;
  std::size_t done_count = 0U;
  std::size_t archived_count = 0U;
  std::uint64_t revision = 0U;
  std::optional<std::string> picker_view = std::nullopt;
  std::optional<std::string> notice = std::nullopt;
};

struct TrayChoiceStatus {
  std::string key;
  std::string label;
  std::string kind;
  bool active = false;
  bool live = false;
  bool available = true;
  bool protected_tray = false;
};

struct TrayOperationStatus {
  std::string state;
  std::string branch;
  std::string repository_root;
};

struct LivePaneStatus {
  std::string tray_key;
  std::string tray_label;
  PaneId pane_id;
  bool active_tray = false;
  bool focused = false;
  bool busy = false;
  std::optional<std::string> agent_session_id = std::nullopt;
};

struct ParentStatus {
  bool command_mode;
  TrayId active_tray;
  std::optional<std::string> active_tray_label = std::nullopt;
  ParentOverlayKind overlay;
  std::optional<int> worktree_overlay_start_row = std::nullopt;
  std::optional<WorktreeOverlayControls> worktree_overlay_controls = std::nullopt;
  ParentPaneMode pane_mode;
  std::size_t pane_selected_nodes;
  std::optional<AgentQueueStatus> agent_queue = std::nullopt;
  std::optional<ClipboardStatus> clipboard = std::nullopt;
  std::optional<std::string> worktree_launch_provider = std::nullopt;
  std::optional<FileSearchSidePaneStatus> file_search = std::nullopt;
  std::optional<LedgerSidePaneStatus> ledger = std::nullopt;
  std::vector<TrayChoiceStatus> trays;
  std::vector<LivePaneStatus> panes;
  std::vector<std::string> repositories;
  std::map<std::string, std::string> repository_nicknames;
  std::optional<TrayOperationStatus> tray_operation = std::nullopt;
  std::optional<HostResourcesStatus> host_resources = std::nullopt;
};

}  // namespace moe::parent
