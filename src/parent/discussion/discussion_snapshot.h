#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/discussion/discussion_id.h"

namespace moe::parent {

inline constexpr std::size_t MAX_SNAPSHOT_PATCH_BYTES = std::size_t{256U} * 1024U;
inline constexpr std::size_t MAX_SNAPSHOT_UNTRACKED_FILES = 20U;
inline constexpr std::size_t MAX_SNAPSHOT_UNTRACKED_FILE_BYTES = std::size_t{32U} * 1024U;
inline constexpr std::size_t MAX_SNAPSHOT_UNTRACKED_TOTAL_BYTES = std::size_t{128U} * 1024U;
inline constexpr std::size_t MAX_SNAPSHOT_TEST_OUTPUT_BYTES = std::size_t{32U} * 1024U;

struct CapturedUntrackedFile {
  std::string relative_path;
  std::string contents;

  [[nodiscard]] friend bool operator==(CapturedUntrackedFile const& lhs,
                                       CapturedUntrackedFile const& rhs) = default;
};

struct DiscussionSnapshotRequest {
  std::filesystem::path workspace_path;
  std::optional<std::string> explicit_base_commit = std::nullopt;
  std::optional<std::string> implementer_start_commit = std::nullopt;
  std::optional<std::string> test_output = std::nullopt;
  std::optional<std::string> git_executable = std::nullopt;
};

struct DiscussionSnapshot {
  SnapshotFingerprint fingerprint;
  std::string base_commit;
  std::string head_commit;
  std::string status_summary;
  std::string base_to_head_patch;
  std::string staged_patch;
  std::string unstaged_patch;
  std::vector<CapturedUntrackedFile> untracked_files;
  std::string test_output;
  bool has_changes = false;
  bool incomplete = false;
  std::vector<std::string> incomplete_reasons;

  [[nodiscard]] friend bool operator==(DiscussionSnapshot const& lhs,
                                       DiscussionSnapshot const& rhs) = default;
};

struct DiscussionSnapshotCaptureResult {
  std::optional<DiscussionSnapshot> snapshot = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

[[nodiscard]] std::optional<std::string> capture_git_head_commit(
    std::filesystem::path const& workspace_path,
    std::optional<std::string> const& git_executable = std::nullopt);

[[nodiscard]] DiscussionSnapshotCaptureResult capture_discussion_snapshot(
    DiscussionSnapshotRequest const& request);

}  // namespace moe::parent
