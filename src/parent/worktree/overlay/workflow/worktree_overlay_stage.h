#pragma once

#include <cstdint>

namespace moe::parent {

enum class WorktreeOverlayStage : std::uint8_t {
  SWITCH_WORKTREE,
  WORKTREE_REPOSITORY,
  WORKTREE_BRANCH,
  REPOSITORY_ROOT,
  REPOSITORY_CLONE_URL,
  REPOSITORY_NICKNAME,
  MANAGE_REPOSITORIES_PICKER,
  MANAGE_REPOSITORY_NICKNAME,
  RUNNING,
  RESULT,
};

}  // namespace moe::parent
