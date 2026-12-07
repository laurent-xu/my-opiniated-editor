#pragma once

#include <filesystem>
#include <string>

namespace moe::parent {

struct ParentCommandDispatcherConfig {
  std::filesystem::path parent_executable;
  std::filesystem::path protected_worktree_path;
  std::filesystem::path worktree_registry_path;
  std::string git_executable;
  std::string fzf_executable;
  bool confirm_last_pane_close = true;
};

}  // namespace moe::parent
