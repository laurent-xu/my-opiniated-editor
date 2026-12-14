#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace moe::parent {

struct AgentRepositoryScope {
  std::filesystem::path repository_root;
  std::filesystem::path worktree_root;
  bool has_bare_ancestor_marker = false;

  [[nodiscard]] friend bool operator==(AgentRepositoryScope const& lhs,
                                       AgentRepositoryScope const& rhs) = default;
};

[[nodiscard]] std::optional<AgentRepositoryScope> resolve_agent_repository_scope(
    std::filesystem::path const& workspace_path);

[[nodiscard]] std::string antigravity_repo_project_id(std::filesystem::path const& repository_root);

[[nodiscard]] std::optional<std::string> ensure_antigravity_repo_project(
    std::filesystem::path const& repository_root,
    std::optional<std::filesystem::path> const& projects_dir_override = std::nullopt);

[[nodiscard]] std::optional<std::string> load_claude_repo_permissions_json(
    AgentRepositoryScope const& scope);

}  // namespace moe::parent
