#pragma once

#include <cstdint>

namespace moe::parent {

enum class ParentOverlayKind : std::uint8_t {
  NONE,
  WORKTREE_MANAGEMENT,
  AGENT_PICKER,
  CLIPBOARD_PICKER,
  SEARCH_EDITOR,
};

}  // namespace moe::parent
