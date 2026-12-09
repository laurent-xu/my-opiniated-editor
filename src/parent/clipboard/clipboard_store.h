#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/clipboard/clipboard_types.h"

namespace moe::parent {

struct ClipboardIndexSnapshot {
  std::uint64_t next_sequence = 1U;
  std::uint64_t next_entry_id = 1U;
  std::vector<ClipboardEntryMetadata> short_entries;
  std::vector<ClipboardEntryMetadata> long_entries;
};

struct ClipboardBlobWrite {
  std::string_view sha256_hex;
  std::string_view content;
};

class ClipboardStore {
 public:
  static constexpr std::uint32_t FORMAT_VERSION = 1U;

  explicit ClipboardStore(std::filesystem::path directory_path);

  [[nodiscard]] static std::filesystem::path default_directory();

  [[nodiscard]] ClipboardIndexSnapshot load() const;
  void save(ClipboardIndexSnapshot const& snapshot) const;
  void write_blob(ClipboardBlobWrite blob) const;
  [[nodiscard]] std::optional<std::string> read_blob(std::string_view sha256_hex) const;
  void gc_blobs(std::vector<std::string> const& referenced_hashes) const;

  [[nodiscard]] std::filesystem::path const& directory() const noexcept { return base_dir; }
  [[nodiscard]] std::filesystem::path index_path() const;
  [[nodiscard]] std::filesystem::path blobs_directory() const;

 private:
  [[nodiscard]] std::filesystem::path blob_path(std::string_view sha256_hex) const;

  std::filesystem::path base_dir;
};

}  // namespace moe::parent
