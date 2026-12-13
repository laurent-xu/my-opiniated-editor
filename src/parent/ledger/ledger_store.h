#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include "src/base/owned_file_descriptor.h"
#include "src/parent/ledger/ledger_types.h"

namespace moe::parent {

struct LedgerStoreSnapshot {
  std::uint64_t next_item_id = 1U;
  std::uint64_t revision = 0U;
  std::vector<LedgerItem> items;
};

struct LedgerStoreSignature {
  std::uint64_t dev = 0U;
  std::uint64_t ino = 0U;
  std::int64_t mtime_ns = 0;
  std::uint64_t size = 0U;
  bool exists = false;

  [[nodiscard]] bool operator==(LedgerStoreSignature const&) const = default;
};

class LedgerStore {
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

  explicit LedgerStore(std::filesystem::path directory_path);

  [[nodiscard]] static std::filesystem::path default_directory();

  [[nodiscard]] ScopedLock lock_exclusive() const;
  [[nodiscard]] ScopedLock lock_shared() const;
  [[nodiscard]] LedgerStoreSignature signature() const;
  [[nodiscard]] LedgerStoreSnapshot load() const;
  void save(LedgerStoreSnapshot const& snapshot) const;

  [[nodiscard]] std::filesystem::path const& directory() const noexcept { return base_dir; }
  [[nodiscard]] std::filesystem::path index_path() const;
  [[nodiscard]] std::filesystem::path lock_path() const;

 private:
  std::filesystem::path base_dir;
};

}  // namespace moe::parent
