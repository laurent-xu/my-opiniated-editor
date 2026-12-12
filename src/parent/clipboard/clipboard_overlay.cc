#include "src/parent/clipboard/clipboard_overlay.h"

#include <cstddef>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/parent/clipboard/clipboard_manager.h"
#include "src/parent/clipboard/clipboard_store.h"
#include "src/parent/overlay/path_picker_overlay.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_PREVIEW_OUTPUT_BYTES = 16384U;

std::string prompt_for_view(ClipboardView const view) {
  switch (view) {
    case ClipboardView::ALL:
      return "Clipboard [All | Tab: Short]> ";
    case ClipboardView::SHORT:
      return "Clipboard [Short | Tab: Long]> ";
    case ClipboardView::LONG:
      return "Clipboard [Long | Tab: All]> ";
  }
  return "Clipboard> ";
}

std::string placeholder_for_view(ClipboardView const view) {
  switch (view) {
    case ClipboardView::ALL:
      return "(clipboard is empty)";
    case ClipboardView::SHORT:
      return "(no short clipboard entries)";
    case ClipboardView::LONG:
      return "(no long clipboard entries)";
  }
  return "(clipboard is empty)";
}

std::size_t index_for_entry(std::vector<ClipboardPickerRow> const& rows,
                            std::optional<ClipboardEntryId> const& entry_id) {
  if (!entry_id.has_value()) {
    return 0U;
  }
  for (std::size_t index = 0U; index < rows.size(); ++index) {
    if (rows[index].id == *entry_id) {
      return index;
    }
  }
  return 0U;
}

std::optional<ClipboardEntryMetadata> find_entry_in_snapshot(ClipboardIndexSnapshot const& snapshot,
                                                             std::string_view const entry_id) {
  for (ClipboardEntryMetadata const& meta : snapshot.short_entries) {
    if (meta.id.value() == entry_id) {
      return meta;
    }
  }
  for (ClipboardEntryMetadata const& meta : snapshot.long_entries) {
    if (meta.id.value() == entry_id) {
      return meta;
    }
  }
  return std::nullopt;
}

}  // namespace

std::vector<ClipboardPickerRow> build_clipboard_picker_rows(ClipboardManager const& manager,
                                                            ClipboardView const view,
                                                            std::int64_t const now_ms) {
  std::vector<ClipboardEntryMetadata> const entries = manager.list(view);
  std::vector<ClipboardPickerRow> rows;
  rows.reserve(entries.size());
  for (ClipboardEntryMetadata const& meta : entries) {
    std::string line;
    line.append(meta.tier == ClipboardTier::SHORT ? "[S] " : "[L] ");
    line.append(format_clipboard_byte_size(meta.byte_size));
    line.append("  ");
    line.append(format_clipboard_relative_age_ms(now_ms - meta.updated_at_ms));
    line.append(" | ");
    line.append(meta.preview_line);
    rows.push_back(ClipboardPickerRow{.id = meta.id, .display_line = std::move(line)});
  }
  return rows;
}

int run_clipboard_preview_command(std::filesystem::path const& store_directory,
                                  std::string_view const entry_id) {
  if (entry_id.empty()) {
    return 0;
  }
  try {
    ClipboardStore const store(store_directory);
    std::optional<ClipboardEntryMetadata> meta;
    std::optional<std::string> text;
    {
      ClipboardStore::ScopedLock const lock = store.lock_shared();
      ClipboardIndexSnapshot const snapshot = store.load();
      meta = find_entry_in_snapshot(snapshot, entry_id);
      if (meta.has_value()) {
        if (meta->tier == ClipboardTier::SHORT) {
          text = meta->inline_text.value_or(std::string{});
        } else {
          text = store.read_blob(meta->sha256_hex);
        }
      }
    }
    if (!text.has_value()) {
      return 0;
    }
    if (text->size() <= MAX_PREVIEW_OUTPUT_BYTES) {
      std::cout << *text;
    } else {
      std::cout << std::string_view(text->data(), MAX_PREVIEW_OUTPUT_BYTES) << "\n\n... [truncated "
                << format_clipboard_byte_size(text->size()) << " total] ...\n";
    }
  } catch (std::exception const&) {
    return 0;
  }
  return 0;
}

std::unique_ptr<ClipboardOverlay> ClipboardOverlay::start(
    std::string fzf_executable, ClipboardView const view, std::vector<ClipboardPickerRow> rows,
    base::TerminalSize const parent_size, std::optional<ClipboardEntryId> const& initial_entry_id,
    std::string preview_command) {
  return std::unique_ptr<ClipboardOverlay>(
      new ClipboardOverlay(std::move(fzf_executable), view, std::move(rows), parent_size,
                           initial_entry_id, std::move(preview_command)));
}

ClipboardOverlay::ClipboardOverlay(std::string fzf_executable, ClipboardView const view,
                                   std::vector<ClipboardPickerRow> rows,
                                   base::TerminalSize const parent_size,
                                   std::optional<ClipboardEntryId> const& initial_entry_id,
                                   std::string preview_command)
    : fzf_path(std::move(fzf_executable)),
      current_view(view),
      current_rows(std::move(rows)),
      current_size(parent_size),
      current_preview_command(std::move(preview_command)) {
  start_picker(initial_entry_id);
}

ClipboardOverlay::~ClipboardOverlay() = default;

void ClipboardOverlay::start_picker(std::optional<ClipboardEntryId> const& preferred_entry_id) {
  std::vector<std::filesystem::path> candidates;
  bool const has_rows = !current_rows.empty();
  if (!has_rows) {
    candidates.emplace_back(placeholder_for_view(current_view));
  } else {
    candidates.reserve(current_rows.size());
    for (ClipboardPickerRow const& row : current_rows) {
      candidates.emplace_back(row.id.value() + "\t" + row.display_line);
    }
  }
  std::size_t const initial_index = index_for_entry(current_rows, preferred_entry_id);
  std::string const preview = has_rows ? current_preview_command : std::string{};
  picker = PathPickerOverlay::start(fzf_path, candidates, prompt_for_view(current_view),
                                    current_size, initial_index, preview, has_rows);
}

void ClipboardOverlay::write_input(std::string_view const bytes) {
  if (picker != nullptr) {
    picker->write_input(bytes);
  }
}

bool ClipboardOverlay::read_process_output() {
  return picker != nullptr && picker->read_process_output();
}

bool ClipboardOverlay::refresh_process_state() {
  return picker != nullptr && picker->refresh_process_state();
}

void ClipboardOverlay::resize(base::TerminalSize const size) {
  current_size = size;
  if (picker != nullptr) {
    picker->resize(size);
  }
}

std::optional<base::FileDescriptor> ClipboardOverlay::process_file_descriptor() const {
  return picker != nullptr ? picker->process_file_descriptor() : std::nullopt;
}

std::string ClipboardOverlay::redraw_output() const {
  return picker != nullptr ? picker->redraw_output() : std::string{};
}

void ClipboardOverlay::reload(ClipboardView const view, std::vector<ClipboardPickerRow> rows,
                              std::optional<ClipboardEntryId> const& preferred_entry_id,
                              std::string preview_command) {
  std::optional<ClipboardEntryId> const keep =
      preferred_entry_id.has_value() ? preferred_entry_id : highlighted_entry_id();
  current_view = view;
  current_rows = std::move(rows);
  if (!preview_command.empty()) {
    current_preview_command = std::move(preview_command);
  }
  start_picker(keep);
}

bool ClipboardOverlay::finished() const noexcept { return picker != nullptr && picker->finished(); }

int ClipboardOverlay::opaque_region_start_row() const noexcept {
  return picker != nullptr ? picker->available_region_above().rows : 0;
}

std::optional<ClipboardEntryId> ClipboardOverlay::selected_entry_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->selected_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return std::nullopt;
  }
  return current_rows[*index].id;
}

std::optional<ClipboardEntryId> ClipboardOverlay::highlighted_entry_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->highlighted_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return current_rows.front().id;
  }
  return current_rows[*index].id;
}

}  // namespace moe::parent
