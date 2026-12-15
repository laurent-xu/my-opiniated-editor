#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/parent/discussion/discussion.h"

namespace moe::parent {

class DiscussionStoreCorruptError : public std::invalid_argument {
 public:
  using std::invalid_argument::invalid_argument;
};

class DiscussionStoreUnsupportedFormatError : public std::invalid_argument {
 public:
  using std::invalid_argument::invalid_argument;
};

struct DiscussionStoreSnapshot {
  std::vector<Discussion> discussions;
  std::vector<std::string> unified_priority_order;
};

class DiscussionStore {
 public:
  // Format v2 supports iterative discussions; format v3 adds synthesis mode, manager_provider, and
  // parallel active_turns. Saves emit v2 when iterative-only so older v2 binaries stay compatible,
  // and emit v3 whenever any synthesis data exists so older v2 binaries preserve it read-only.
  static constexpr std::uint32_t FORMAT_VERSION_V2 = 2U;
  static constexpr std::uint32_t FORMAT_VERSION_V3 = 3U;
  static constexpr std::uint32_t FORMAT_VERSION = FORMAT_VERSION_V3;

  explicit DiscussionStore(std::filesystem::path file_path);

  [[nodiscard]] static std::filesystem::path default_path();

  [[nodiscard]] std::filesystem::path const& path() const noexcept { return store_path; }
  [[nodiscard]] bool conflicts_with_workspace(std::filesystem::path const& workspace_path) const;

  [[nodiscard]] DiscussionStoreSnapshot load_snapshot() const;
  [[nodiscard]] std::vector<Discussion> load() const;
  [[nodiscard]] std::vector<Discussion> load_and_reconcile_restart(DiscussionTimestamp now) const;
  void save(std::vector<Discussion> const& discussions,
            std::vector<std::string> const& unified_priority_order = {}) const;

 private:
  std::filesystem::path store_path;
};

}  // namespace moe::parent
