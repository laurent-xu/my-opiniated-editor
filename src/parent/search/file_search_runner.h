#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"

namespace moe::parent {

inline constexpr std::size_t MAX_DISPLAYED_FILE_SEARCH_RESULTS = 500U;
inline constexpr std::size_t MAX_COPY_ALL_FILE_PATHS = 2000U;

struct FileSearchRequest {
  std::uint64_t search_id = 0U;
  std::filesystem::path root_directory;
  std::string file_query;
  bool file_regex = false;
  std::string content_query;
  bool content_regex = false;
  std::string rg_executable = "rg";
};

struct FileSearchItem {
  std::string relative_path;
  std::string absolute_path;
  int match_count = 0;
  int first_line = 0;
  std::string first_snippet;
  int fuzzy_score = 0;
};

struct FileSearchResponse {
  std::uint64_t search_id = 0U;
  std::string root_directory;
  std::vector<FileSearchItem> items;
  std::vector<std::string> all_matched_paths;
  std::size_t total_matches = 0U;
  bool truncated = false;
  std::optional<std::string> error;
};

struct FilePreviewRequest {
  std::filesystem::path file_path;
  int target_line = 0;
  int context_lines = 40;
};

struct FilePreviewResponse {
  std::string path;
  int start_line = 1;
  int highlight_line = 0;
  std::vector<std::string> lines;
  std::optional<std::string> error;
};

[[nodiscard]] std::string configured_rg_executable();
[[nodiscard]] std::filesystem::path expand_search_folder(
    std::string_view raw_folder, std::filesystem::path const& fallback_root);
[[nodiscard]] FileSearchResponse execute_file_search(FileSearchRequest const& request,
                                                     std::atomic<bool> const* cancelled = nullptr);
[[nodiscard]] FilePreviewResponse read_file_preview(FilePreviewRequest const& request);

class AsyncFileSearchRunner {
 public:
  AsyncFileSearchRunner();
  AsyncFileSearchRunner(AsyncFileSearchRunner const&) = delete;
  AsyncFileSearchRunner& operator=(AsyncFileSearchRunner const&) = delete;
  ~AsyncFileSearchRunner();

  void start_search(FileSearchRequest request);
  void cancel();
  [[nodiscard]] base::FileDescriptor notification_descriptor() const noexcept {
    return notify_read.get();
  }
  [[nodiscard]] std::optional<FileSearchResponse> take_completed_response();

 private:
  void notify_ready();
  void drain_notifications();
  void reap_finished_workers();
  void shutdown_and_join();

  struct WorkerEntry {
    std::shared_ptr<std::atomic<bool>> cancel_flag;
    std::shared_ptr<std::atomic<bool>> done;
    std::thread thread;
  };

  base::OwnedFileDescriptor notify_read;
  base::OwnedFileDescriptor notify_write;
  std::mutex mutex;
  std::shared_ptr<std::atomic<bool>> active_cancel;
  std::optional<FileSearchResponse> completed_response;
  std::vector<WorkerEntry> workers;
};

}  // namespace moe::parent
