#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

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

struct ParentStatus {
  bool command_mode;
  TrayId active_tray;
  ParentOverlayKind overlay;
  std::optional<int> worktree_overlay_start_row = std::nullopt;
  std::optional<WorktreeOverlayControls> worktree_overlay_controls = std::nullopt;
  ParentPaneMode pane_mode;
  std::size_t pane_selected_nodes;
};

}  // namespace moe::parent
