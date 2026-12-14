#include "src/parent/worktree/worktree_candidate_finder.h"

#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "src/parent/worktree/git_worktree_list.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/process/command_runner.h"

namespace moe::parent {
namespace {

bool is_existing_directory(std::filesystem::path const& path) {
  std::error_code error;
  bool const result = std::filesystem::is_directory(path, error);
  return error == std::error_code{} && result;
}

bool has_git_marker(std::filesystem::path const& worktree) {
  std::error_code error;
  bool const exists = std::filesystem::exists(worktree / ".git", error);
  return error == std::error_code{} && exists;
}

std::optional<std::filesystem::path> normalized_existing_directory(
    std::filesystem::path const& path) {
  if (path.empty() || !path.is_absolute()) {
    return std::nullopt;
  }
  std::error_code error;
  std::filesystem::path normalized = std::filesystem::weakly_canonical(path, error);
  if (error != std::error_code{}) {
    return std::nullopt;
  }
  if (!is_existing_directory(normalized)) {
    return std::nullopt;
  }
  return normalized;
}

}  // namespace

WorktreeCandidateFinder::WorktreeCandidateFinder(std::string executable)
    : git_executable(std::move(executable)) {
  if (git_executable.empty()) {
    throw std::invalid_argument("git executable must not be empty");
  }
}

std::vector<std::filesystem::path> WorktreeCandidateFinder::find_available(
    std::filesystem::path const& registry_path) const {
  std::vector<AvailableWorktree> const detailed = find_available_details(registry_path);
  std::vector<std::filesystem::path> paths;
  paths.reserve(detailed.size());
  for (AvailableWorktree const& entry : detailed) {
    paths.push_back(entry.path);
  }
  return paths;
}

std::vector<AvailableWorktree> WorktreeCandidateFinder::find_available_details(
    std::filesystem::path const& registry_path) const {
  persistence::WorktreeRegistry const registry = WorktreeRegistryStore(registry_path).load();
  std::map<std::filesystem::path, AvailableWorktree> candidates;

  for (persistence::Repository const& repository : registry.repositories()) {
    std::filesystem::path const repository_root(repository.root_path());
    std::filesystem::path const bare_directory = repository_root / ".bare";
    if (!is_existing_directory(repository_root) || !is_existing_directory(bare_directory)) {
      continue;
    }

    process::CommandResult const result =
        process::run_command({git_executable, "--git-dir", bare_directory.string(), "worktree",
                              "list", "--porcelain", "-z"},
                             process::StandardOutputMode::CAPTURE);
    if (!result.exit_status.succeeded()) {
      continue;
    }

    std::map<std::filesystem::path, std::optional<std::string>> live_worktrees;
    for (GitWorktreeListEntry const& entry : parse_git_worktree_list(result.standard_output)) {
      if (entry.bare || entry.prunable) {
        continue;
      }
      if (std::optional<std::filesystem::path> const normalized =
              normalized_existing_directory(entry.path);
          normalized.has_value()) {
        live_worktrees.emplace(*normalized, entry.branch);
      }
    }

    for (persistence::Worktree const& tracked : repository.worktrees()) {
      std::filesystem::path const tracked_path(tracked.path());
      auto const live_it = live_worktrees.find(tracked_path);
      if (live_it != live_worktrees.end() && has_git_marker(tracked_path)) {
        candidates.try_emplace(tracked_path, AvailableWorktree{
                                                 .path = tracked_path,
                                                 .repository_root = repository_root,
                                                 .repository_nickname = repository.nickname(),
                                                 .branch = live_it->second,
                                             });
      }
    }
  }

  std::vector<AvailableWorktree> output;
  output.reserve(candidates.size());
  for (auto& [path, candidate] : candidates) {
    output.push_back(std::move(candidate));
  }
  return output;
}

}  // namespace moe::parent
