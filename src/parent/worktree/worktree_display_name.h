#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "src/parent/tray/tray_id.h"
#include "src/parent/worktree/registry/worktree_registry.pb.h"

namespace moe::parent {

[[nodiscard]] std::optional<std::string> read_worktree_branch_from_git_dir(
    std::filesystem::path const& worktree_root);

class WorktreeDisplayIndex {
 public:
  WorktreeDisplayIndex() = default;

  [[nodiscard]] static WorktreeDisplayIndex build(
      persistence::WorktreeRegistry const& registry,
      std::map<std::filesystem::path, std::string> known_worktree_branches = {});

  [[nodiscard]] std::optional<std::string> repository_nickname(
      std::filesystem::path const& repository_root) const;
  [[nodiscard]] std::optional<std::filesystem::path> find_repository_by_nickname(
      std::string_view nickname) const;
  [[nodiscard]] std::optional<std::filesystem::path> owning_repository_root(
      std::filesystem::path const& worktree_root) const;
  [[nodiscard]] std::optional<std::string> worktree_branch(
      std::filesystem::path const& worktree_root) const;

  [[nodiscard]] std::string format_repository_name(
      std::filesystem::path const& repository_root) const;
  [[nodiscard]] std::string format_repository_picker_line(
      std::filesystem::path const& repository_root) const;
  [[nodiscard]] std::string format_worktree_label(std::filesystem::path const& worktree_root) const;
  [[nodiscard]] std::string format_tray_label(TrayId const& tray_id) const;
  [[nodiscard]] std::string format_tray_key_label(std::string_view tray_key) const;

  [[nodiscard]] std::map<std::string, std::string> repository_nicknames() const;

 private:
  struct RepositoryEntry {
    std::filesystem::path root_path;
    std::string nickname;
    std::string display_name;
  };

  std::map<std::filesystem::path, RepositoryEntry> repositories;
  std::map<std::string, std::filesystem::path> nickname_to_root;
  std::map<std::filesystem::path, std::filesystem::path> tracked_worktree_to_repo;
  std::map<std::filesystem::path, std::string> cached_worktree_branches;
};

}  // namespace moe::parent
