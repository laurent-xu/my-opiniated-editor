#include "src/parent/clipboard/clipboard_manager.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/sha256.h"

namespace moe::parent {
namespace {

std::vector<std::string> referenced_long_hashes(std::deque<ClipboardEntryMetadata> const& queue) {
  std::vector<std::string> hashes;
  hashes.reserve(queue.size());
  for (ClipboardEntryMetadata const& meta : queue) {
    hashes.push_back(meta.sha256_hex);
  }
  return hashes;
}

}  // namespace

std::int64_t current_clipboard_timestamp_ms() {
  auto const now = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

std::string format_clipboard_byte_size(std::size_t const bytes) {
  if (bytes < 1024U) {
    return std::to_string(bytes) + "B";
  }
  std::ostringstream out;
  out << std::fixed << std::setprecision(1);
  if (bytes < static_cast<std::size_t>(1024U) * 1024U) {
    out << (static_cast<double>(bytes) / 1024.0) << "KiB";
    return out.str();
  }
  out << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << "MiB";
  return out.str();
}

std::string format_clipboard_relative_age_ms(std::int64_t const elapsed_ms) {
  if (elapsed_ms <= 0) {
    return "now";
  }
  std::int64_t const seconds = elapsed_ms / 1000;
  if (seconds < 60) {
    return std::to_string(seconds) + "s";
  }
  std::int64_t const minutes = seconds / 60;
  if (minutes < 60) {
    return std::to_string(minutes) + "m";
  }
  std::int64_t const hours = minutes / 60;
  if (hours < 24) {
    return std::to_string(hours) + "h";
  }
  std::int64_t const days = hours / 24;
  return std::to_string(days) + "d";
}

std::string sanitize_clipboard_preview_line(std::string_view const text,
                                            std::size_t const max_chars) {
  std::string out;
  out.reserve(std::min(text.size(), max_chars + 3U));
  bool last_was_space = true;
  for (unsigned char const byte : text) {
    if (out.size() >= max_chars) {
      out.append("...");
      break;
    }
    if (byte == '\r' || byte == '\n' || byte == '\t' || byte == ' ') {
      if (!last_was_space) {
        out.push_back(' ');
        last_was_space = true;
      }
      continue;
    }
    if (byte < 0x20U || byte == 0x7fU) {
      continue;
    }
    out.push_back(static_cast<char>(byte));
    last_was_space = false;
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  if (out.empty()) {
    return "(whitespace)";
  }
  return out;
}

ClipboardManager ClipboardManager::load_or_recover(std::filesystem::path store_directory,
                                                   ClipboardConfig const config_value) {
  ClipboardStore store(std::move(store_directory));
  try {
    ClipboardIndexSnapshot snapshot;
    ClipboardIndexSignature sig;
    {
      ClipboardStore::ScopedLock const lock = store.lock_shared();
      snapshot = store.load();
      sig = store.index_signature();
    }
    ClipboardManager manager(std::move(store), config_value, std::move(snapshot), sig);
    return manager;
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: failed to load clipboard store (" << store.directory().string()
              << "): " << error.what() << "; verifying under exclusive lock\n";
    try {
      ClipboardStore::ScopedLock const exclusive_lock = store.lock_exclusive();
      try {
        ClipboardIndexSnapshot snapshot = store.load();
        ClipboardIndexSignature const sig = store.index_signature();
        ClipboardManager manager(std::move(store), config_value, std::move(snapshot), sig);
        return manager;
      } catch (std::exception const&) {
        std::error_code rename_error;
        std::filesystem::path const index = store.index_path();
        std::filesystem::path backup = index;
        backup += ".corrupt";
        std::filesystem::rename(index, backup, rename_error);
      }
    } catch (std::exception const& lock_error) {
      std::cerr << "workspace_parent: clipboard recovery lock error: " << lock_error.what() << '\n';
    }
    ClipboardManager recovered(std::move(store), config_value, ClipboardIndexSnapshot{},
                               ClipboardIndexSignature{});
    recovered.set_notice("Recovered from unreadable clipboard state");
    return recovered;
  }
}

ClipboardManager::ClipboardManager(ClipboardStore store_value, ClipboardConfig const config_value,
                                   ClipboardIndexSnapshot snapshot,
                                   ClipboardIndexSignature const signature)
    : store(std::move(store_value)), config(config_value), last_loaded_signature(signature) {
  apply_snapshot(std::move(snapshot));
}

void ClipboardManager::apply_snapshot(ClipboardIndexSnapshot snapshot) {
  short_queue.clear();
  long_queue.clear();
  long_total_bytes = 0U;
  next_sequence = std::max<std::uint64_t>(1U, snapshot.next_sequence);
  next_entry_id = std::max<std::uint64_t>(1U, snapshot.next_entry_id);
  for (ClipboardEntryMetadata& meta : snapshot.short_entries) {
    next_sequence = std::max(next_sequence, meta.sequence + 1U);
    short_queue.push_back(std::move(meta));
  }
  for (ClipboardEntryMetadata& meta : snapshot.long_entries) {
    if (!store.read_blob(meta.sha256_hex).has_value()) {
      continue;
    }
    next_sequence = std::max(next_sequence, meta.sequence + 1U);
    long_total_bytes += meta.byte_size;
    long_queue.push_back(std::move(meta));
  }
  enforce_limits();
}

bool ClipboardManager::reload_if_changed_unlocked() {
  ClipboardIndexSignature const current = store.index_signature();
  if (current == last_loaded_signature) {
    return false;
  }
  try {
    ClipboardIndexSnapshot snapshot = store.load();
    apply_snapshot(std::move(snapshot));
    last_loaded_signature = current;
    return true;
  } catch (std::exception const&) {
    return false;
  }
}

bool ClipboardManager::reload_if_changed() {
  if (store.index_signature() == last_loaded_signature) {
    return false;
  }
  ClipboardStore::ScopedLock const lock = store.lock_shared();
  return reload_if_changed_unlocked();
}

ClipboardEntryId ClipboardManager::allocate_id() {
  return ClipboardEntryId("clip-" + std::to_string(next_entry_id++));
}

ClipboardPushResult ClipboardManager::push(std::string_view const text,
                                           ClipboardSource const source,
                                           std::int64_t const now_ms) {
  if (text.empty()) {
    return {.accepted = false, .changed = false, .entry = std::nullopt, .error = std::nullopt};
  }
  if (text.size() > config.max_single_entry_bytes) {
    std::string const message = "Clipboard entry exceeds " +
                                format_clipboard_byte_size(config.max_single_entry_bytes) +
                                " limit";
    status_notice = message;
    return {.accepted = false, .changed = false, .entry = std::nullopt, .error = message};
  }

  ClipboardStore::ScopedLock const lock = store.lock_exclusive();
  static_cast<void>(reload_if_changed_unlocked());

  std::string const hash = base::sha256_hex(text);
  ClipboardTier const tier =
      text.size() <= config.short_max_bytes ? ClipboardTier::SHORT : ClipboardTier::LONG;
  std::deque<ClipboardEntryMetadata>& target_queue =
      tier == ClipboardTier::SHORT ? short_queue : long_queue;

  // If the current global top already has identical content, avoid redundant disk writes.
  if (std::optional<ClipboardEntryMetadata> const top = latest_metadata();
      top.has_value() && top->sha256_hex == hash && top->byte_size == text.size()) {
    if (std::optional<ClipboardEntry> resolved = resolve_entry(*top);
        resolved.has_value() && resolved->text == text) {
      return {
          .accepted = true, .changed = false, .entry = std::move(resolved), .error = std::nullopt};
    }
  }

  // LRU deduplication inside the target queue: move exact match to front.
  for (auto it = target_queue.begin(); it != target_queue.end(); ++it) {
    if (it->sha256_hex == hash && it->byte_size == text.size()) {
      std::optional<ClipboardEntry> existing = resolve_entry(*it);
      if (existing.has_value() && existing->text == text) {
        ClipboardEntryMetadata promoted = std::move(*it);
        target_queue.erase(it);
        promoted.sequence = next_sequence++;
        promoted.source = source;
        promoted.updated_at_ms = now_ms;
        target_queue.push_front(promoted);
        persist();
        return {
            .accepted = true,
            .changed = true,
            .entry = ClipboardEntry{.metadata = std::move(promoted), .text = std::string(text)},
            .error = std::nullopt,
        };
      }
    }
  }

  if (tier == ClipboardTier::LONG) {
    store.write_blob({.sha256_hex = hash, .content = text});
  }

  ClipboardEntryMetadata meta{
      .id = allocate_id(),
      .sequence = next_sequence++,
      .tier = tier,
      .source = source,
      .updated_at_ms = now_ms,
      .byte_size = text.size(),
      .sha256_hex = hash,
      .preview_line = sanitize_clipboard_preview_line(text),
      .inline_text = tier == ClipboardTier::SHORT ? std::optional<std::string>(text) : std::nullopt,
  };
  target_queue.push_front(meta);
  if (tier == ClipboardTier::LONG) {
    long_total_bytes += meta.byte_size;
  }

  enforce_limits();
  persist();
  return {
      .accepted = true,
      .changed = true,
      .entry = ClipboardEntry{.metadata = std::move(meta), .text = std::string(text)},
      .error = std::nullopt,
  };
}

std::optional<ClipboardEntry> ClipboardManager::promote(ClipboardEntryId const& id,
                                                        std::int64_t const now_ms) {
  ClipboardStore::ScopedLock const lock = store.lock_exclusive();
  static_cast<void>(reload_if_changed_unlocked());

  auto promote_in =
      [&](std::deque<ClipboardEntryMetadata>& queue) -> std::optional<ClipboardEntry> {
    for (auto it = queue.begin(); it != queue.end(); ++it) {
      if (it->id != id) {
        continue;
      }
      std::optional<ClipboardEntry> resolved = resolve_entry(*it);
      if (!resolved.has_value()) {
        return std::nullopt;
      }
      ClipboardEntryMetadata meta = std::move(*it);
      queue.erase(it);
      meta.sequence = next_sequence++;
      meta.updated_at_ms = now_ms;
      queue.push_front(meta);
      persist();
      resolved->metadata = std::move(meta);
      return resolved;
    }
    return std::nullopt;
  };

  if (std::optional<ClipboardEntry> found = promote_in(short_queue); found.has_value()) {
    return found;
  }
  return promote_in(long_queue);
}

std::optional<ClipboardEntryMetadata> ClipboardManager::latest_metadata() const {
  if (short_queue.empty() && long_queue.empty()) {
    return std::nullopt;
  }
  if (short_queue.empty()) {
    return long_queue.front();
  }
  if (long_queue.empty()) {
    return short_queue.front();
  }
  return short_queue.front().sequence >= long_queue.front().sequence ? short_queue.front()
                                                                     : long_queue.front();
}

std::optional<ClipboardEntry> ClipboardManager::latest() const {
  std::optional<ClipboardEntryMetadata> const meta = latest_metadata();
  if (!meta.has_value()) {
    return std::nullopt;
  }
  return resolve_entry(*meta);
}

std::optional<ClipboardEntry> ClipboardManager::entry(ClipboardEntryId const& id) const {
  for (ClipboardEntryMetadata const& meta : short_queue) {
    if (meta.id == id) {
      return resolve_entry(meta);
    }
  }
  for (ClipboardEntryMetadata const& meta : long_queue) {
    if (meta.id == id) {
      return resolve_entry(meta);
    }
  }
  return std::nullopt;
}

std::vector<ClipboardEntryMetadata> ClipboardManager::list(ClipboardView const view) const {
  std::vector<ClipboardEntryMetadata> result;
  if (view == ClipboardView::SHORT) {
    result.assign(short_queue.begin(), short_queue.end());
    return result;
  }
  if (view == ClipboardView::LONG) {
    result.assign(long_queue.begin(), long_queue.end());
    return result;
  }

  result.reserve(short_queue.size() + long_queue.size());
  std::size_t short_idx = 0U;
  std::size_t long_idx = 0U;
  while (short_idx < short_queue.size() && long_idx < long_queue.size()) {
    if (short_queue[short_idx].sequence >= long_queue[long_idx].sequence) {
      result.push_back(short_queue[short_idx++]);
    } else {
      result.push_back(long_queue[long_idx++]);
    }
  }
  while (short_idx < short_queue.size()) {
    result.push_back(short_queue[short_idx++]);
  }
  while (long_idx < long_queue.size()) {
    result.push_back(long_queue[long_idx++]);
  }
  return result;
}

ClipboardStats ClipboardManager::stats() const noexcept {
  return {
      .short_count = short_queue.size(),
      .long_count = long_queue.size(),
      .long_total_bytes = long_total_bytes,
  };
}

void ClipboardManager::set_notice(std::string text) { status_notice = std::move(text); }

std::optional<ClipboardEntry> ClipboardManager::resolve_entry(
    ClipboardEntryMetadata const& meta) const {
  if (meta.tier == ClipboardTier::SHORT) {
    if (!meta.inline_text.has_value()) {
      return std::nullopt;
    }
    return ClipboardEntry{.metadata = meta, .text = *meta.inline_text};
  }
  std::optional<std::string> blob = store.read_blob(meta.sha256_hex);
  if (!blob.has_value()) {
    return std::nullopt;
  }
  return ClipboardEntry{.metadata = meta, .text = std::move(*blob)};
}

void ClipboardManager::enforce_limits() {
  while (short_queue.size() > config.short_max_entries) {
    short_queue.pop_back();
  }
  while (long_queue.size() > 1U && long_total_bytes > config.long_max_total_bytes) {
    long_total_bytes -= long_queue.back().byte_size;
    long_queue.pop_back();
  }
  if (!long_queue.empty() && long_total_bytes > config.long_max_total_bytes) {
    long_total_bytes = 0U;
    long_queue.clear();
  }
}

void ClipboardManager::persist() {
  ClipboardIndexSnapshot snapshot;
  snapshot.next_sequence = next_sequence;
  snapshot.next_entry_id = next_entry_id;
  snapshot.short_entries.assign(short_queue.begin(), short_queue.end());
  snapshot.long_entries.assign(long_queue.begin(), long_queue.end());
  store.save(snapshot);
  store.gc_blobs(referenced_long_hashes(long_queue));
  last_loaded_signature = store.index_signature();
}

}  // namespace moe::parent
