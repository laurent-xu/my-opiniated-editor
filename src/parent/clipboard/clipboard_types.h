#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace moe::parent {

enum class ClipboardTier : std::uint8_t {
  SHORT,
  LONG,
};

enum class ClipboardSource : std::uint8_t {
  PANE_SELECTION,
  EDITOR,
  CLIENT_EXTENSION,
  FILE_SEARCH,
  PROMOTE,
};

enum class ClipboardView : std::uint8_t {
  ALL,
  SHORT,
  LONG,
};

class ClipboardEntryId {
 public:
  explicit ClipboardEntryId(std::string value) : id(std::move(value)) {}

  [[nodiscard]] std::string const& value() const noexcept { return id; }
  [[nodiscard]] bool empty() const noexcept { return id.empty(); }

  bool operator==(ClipboardEntryId const&) const = default;
  auto operator<=>(ClipboardEntryId const&) const = default;

 private:
  std::string id;
};

struct ClipboardConfig {
  std::size_t short_max_bytes = 4096U;
  std::size_t short_max_entries = 1000U;
  std::size_t long_max_total_bytes = static_cast<std::size_t>(50U) * 1024U * 1024U;
  std::size_t max_single_entry_bytes = static_cast<std::size_t>(16U) * 1024U * 1024U;
};

struct ClipboardEntryMetadata {
  ClipboardEntryId id;
  std::uint64_t sequence = 0U;
  ClipboardTier tier = ClipboardTier::SHORT;
  ClipboardSource source = ClipboardSource::PANE_SELECTION;
  std::int64_t updated_at_ms = 0;
  std::size_t byte_size = 0U;
  std::string sha256_hex;
  std::string preview_line;
  std::optional<std::string> inline_text;
};

struct ClipboardEntry {
  ClipboardEntryMetadata metadata;
  std::string text;
};

struct ClipboardStats {
  std::size_t short_count = 0U;
  std::size_t long_count = 0U;
  std::size_t long_total_bytes = 0U;
};

struct ClipboardPushResult {
  bool accepted = false;
  bool changed = false;
  std::optional<ClipboardEntry> entry;
  std::optional<std::string> error;
};

[[nodiscard]] inline std::string_view clipboard_tier_label(ClipboardTier const tier) noexcept {
  return tier == ClipboardTier::SHORT ? "short" : "long";
}

[[nodiscard]] inline std::string_view clipboard_view_wire_name(ClipboardView const view) noexcept {
  switch (view) {
    case ClipboardView::ALL:
      return "all";
    case ClipboardView::SHORT:
      return "short";
    case ClipboardView::LONG:
      return "long";
  }
  return "all";
}

[[nodiscard]] inline ClipboardView next_clipboard_view(ClipboardView const view,
                                                       bool const backwards = false) noexcept {
  if (!backwards) {
    switch (view) {
      case ClipboardView::ALL:
        return ClipboardView::SHORT;
      case ClipboardView::SHORT:
        return ClipboardView::LONG;
      case ClipboardView::LONG:
        return ClipboardView::ALL;
    }
  } else {
    switch (view) {
      case ClipboardView::ALL:
        return ClipboardView::LONG;
      case ClipboardView::SHORT:
        return ClipboardView::ALL;
      case ClipboardView::LONG:
        return ClipboardView::SHORT;
    }
  }
  return ClipboardView::ALL;
}

}  // namespace moe::parent
