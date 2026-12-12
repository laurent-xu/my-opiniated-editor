#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace moe::parent {

class SelectionSearchHistory {
 public:
  static constexpr std::size_t DEFAULT_MAX_ENTRIES = 500U;
  static constexpr std::size_t MAX_ENTRY_BYTES = static_cast<std::size_t>(16U) * 1024U;

  [[nodiscard]] static std::filesystem::path default_store_path();
  [[nodiscard]] static SelectionSearchHistory load_or_recover(
      std::filesystem::path store_path, std::size_t max_entries = DEFAULT_MAX_ENTRIES);

  bool record(std::string_view query);
  bool reload_if_changed();

  [[nodiscard]] std::vector<std::string> const& entries() const noexcept { return history_entries; }
  [[nodiscard]] std::optional<std::string> entry_at(std::size_t index) const;
  [[nodiscard]] std::filesystem::path const& store_path() const noexcept { return path; }

 private:
  struct FileStamp {
    std::int64_t mtime_sec = 0;
    std::int64_t mtime_nsec = 0;
    std::uint64_t size = 0U;
    std::uint64_t inode = 0U;

    bool operator==(FileStamp const&) const = default;
  };

  SelectionSearchHistory(std::filesystem::path store_path, std::size_t max_entries);

  void load_from_disk();
  void save_to_disk();
  [[nodiscard]] std::optional<FileStamp> current_file_stamp() const;

  std::filesystem::path path;
  std::size_t max_entry_count = DEFAULT_MAX_ENTRIES;
  std::vector<std::string> history_entries;
  std::optional<FileStamp> last_stamp;
};

}  // namespace moe::parent
