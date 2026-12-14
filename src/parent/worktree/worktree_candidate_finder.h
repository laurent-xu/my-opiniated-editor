#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace moe::parent {

struct AvailableWorktree {
  std::filesystem::path path;
  std::filesystem::path repository_root;
  std::string repository_nickname;
  std::optional<std::string> branch;
};

class WorktreeCandidateFinder {
 public:
  explicit WorktreeCandidateFinder(std::string git_executable);

  [[nodiscard]] std::vector<std::filesystem::path> find_available(
      std::filesystem::path const& registry_path) const;
  [[nodiscard]] std::vector<AvailableWorktree> find_available_details(
      std::filesystem::path const& registry_path) const;

 private:
  std::string git_executable;
};

}  // namespace moe::parent
