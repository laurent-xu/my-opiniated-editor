#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/parent/clipboard/clipboard_store.h"
#include "src/parent/clipboard/clipboard_types.h"

namespace moe::parent {

[[nodiscard]] std::int64_t current_clipboard_timestamp_ms();
[[nodiscard]] std::string format_clipboard_byte_size(std::size_t bytes);
[[nodiscard]] std::string format_clipboard_relative_age_ms(std::int64_t elapsed_ms);
[[nodiscard]] std::string sanitize_clipboard_preview_line(std::string_view text,
                                                          std::size_t max_chars = 120U);

class ClipboardManager {
 public:
  [[nodiscard]] static ClipboardManager load_or_recover(std::filesystem::path store_directory,
                                                        ClipboardConfig config = ClipboardConfig{});

  ClipboardPushResult push(std::string_view text, ClipboardSource source,
                           std::int64_t now_ms = current_clipboard_timestamp_ms());
  [[nodiscard]] std::optional<ClipboardEntry> promote(
      ClipboardEntryId const& id, std::int64_t now_ms = current_clipboard_timestamp_ms());
  bool reload_if_changed();
  [[nodiscard]] std::optional<ClipboardEntry> latest() const;
  [[nodiscard]] std::optional<ClipboardEntryMetadata> latest_metadata() const;
  [[nodiscard]] std::optional<ClipboardEntry> entry(ClipboardEntryId const& id) const;
  [[nodiscard]] std::vector<ClipboardEntryMetadata> list(ClipboardView view) const;
  [[nodiscard]] ClipboardStats stats() const noexcept;
  [[nodiscard]] std::optional<std::string> const& notice() const noexcept { return status_notice; }
  void set_notice(std::string text);
  void clear_notice() noexcept { status_notice.reset(); }
  [[nodiscard]] std::filesystem::path const& store_directory() const noexcept {
    return store.directory();
  }

 private:
  ClipboardManager(ClipboardStore store, ClipboardConfig config, ClipboardIndexSnapshot snapshot,
                   ClipboardIndexSignature signature);

  void apply_snapshot(ClipboardIndexSnapshot snapshot);
  bool reload_if_changed_unlocked();
  [[nodiscard]] std::optional<ClipboardEntry> resolve_entry(
      ClipboardEntryMetadata const& meta) const;
  void enforce_limits();
  void persist();
  [[nodiscard]] ClipboardEntryId allocate_id();

  ClipboardStore store;
  ClipboardConfig config;
  ClipboardIndexSignature last_loaded_signature;
  std::uint64_t next_sequence = 1U;
  std::uint64_t next_entry_id = 1U;
  std::deque<ClipboardEntryMetadata> short_queue;
  std::deque<ClipboardEntryMetadata> long_queue;
  std::size_t long_total_bytes = 0U;
  std::optional<std::string> status_notice;
};

}  // namespace moe::parent
