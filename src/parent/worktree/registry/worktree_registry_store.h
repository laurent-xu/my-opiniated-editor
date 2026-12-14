#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "src/parent/worktree/registry/worktree_registry.pb.h"

namespace moe::parent {

class WorktreeRegistryStore {
 public:
  static constexpr std::uint32_t FORMAT_VERSION = 1;

  explicit WorktreeRegistryStore(std::filesystem::path registry_path);

  [[nodiscard]] static std::filesystem::path default_registry_path();
  [[nodiscard]] static persistence::WorktreeRegistry empty_registry();
  [[nodiscard]] static std::string normalize_nickname(std::string_view nickname);

  [[nodiscard]] std::filesystem::path const& path() const noexcept;
  [[nodiscard]] persistence::WorktreeRegistry load() const;
  void save(persistence::WorktreeRegistry const& registry) const;
  void set_repository_nickname(std::filesystem::path const& repository_root,
                               std::string_view nickname) const;

 private:
  std::filesystem::path registry_path;
};

}  // namespace moe::parent
