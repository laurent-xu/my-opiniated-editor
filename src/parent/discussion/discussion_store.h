#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include "src/parent/discussion/discussion.h"

namespace moe::parent {

class DiscussionStore {
 public:
  static constexpr std::uint32_t FORMAT_VERSION = 1U;

  explicit DiscussionStore(std::filesystem::path file_path);

  [[nodiscard]] static std::filesystem::path default_path();

  [[nodiscard]] std::filesystem::path const& path() const noexcept { return store_path; }

  [[nodiscard]] std::vector<Discussion> load() const;
  [[nodiscard]] std::vector<Discussion> load_and_reconcile_restart(DiscussionTimestamp now) const;
  void save(std::vector<Discussion> const& discussions) const;

 private:
  std::filesystem::path store_path;
};

}  // namespace moe::parent
