#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/owned_file_descriptor.h"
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

struct ClipboardIndexSignature {
  std::uint64_t dev = 0U;
  std::uint64_t ino = 0U;
  std::int64_t mtime_ns = 0;
  std::uint64_t size = 0U;
  bool exists = false;

  [[nodiscard]] bool operator==(ClipboardIndexSignature const&) const = default;
};

class ClipboardStore {
 public:
  static constexpr std::uint32_t FORMAT_VERSION = 1U;

  class ScopedLock {
   public:
    explicit ScopedLock(base::OwnedFileDescriptor descriptor);
    ScopedLock(ScopedLock const&) = delete;
    ScopedLock& operator=(ScopedLock const&) = delete;
    ScopedLock(ScopedLock&&) = delete;
    ScopedLock& operator=(ScopedLock&&) = delete;
    ~ScopedLock();

   private:
    base::OwnedFileDescriptor lock_descriptor;
  };

  explicit ClipboardStore(std::filesystem::path directory_path);

  [[nodiscard]] static std::filesystem::path default_directory();

  [[nodiscard]] ScopedLock lock_exclusive() const;
  [[nodiscard]] ScopedLock lock_shared() const;
  [[nodiscard]] ClipboardIndexSignature index_signature() const;
  [[nodiscard]] ClipboardIndexSnapshot load() const;
  void save(ClipboardIndexSnapshot const& snapshot) const;
  void write_blob(ClipboardBlobWrite blob) const;
  [[nodiscard]] bool has_blob(std::string_view sha256_hex) const;
  [[nodiscard]] std::optional<std::string> read_blob(std::string_view sha256_hex) const;
  void gc_blobs(std::vector<std::string> const& referenced_hashes) const;

  [[nodiscard]] std::filesystem::path const& directory() const noexcept { return base_dir; }
  [[nodiscard]] std::filesystem::path index_path() const;
  [[nodiscard]] std::filesystem::path lock_path() const;
  [[nodiscard]] std::filesystem::path blobs_directory() const;

 private:
  [[nodiscard]] std::filesystem::path blob_path(std::string_view sha256_hex) const;

  std::filesystem::path base_dir;
};

}  // namespace moe::parent
