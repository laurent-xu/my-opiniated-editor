#include "src/parent/ledger/ledger_overlay.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/parent/ledger/ledger_manager.h"
#include "src/parent/ledger/ledger_store.h"
#include "src/parent/overlay/path_picker_overlay.h"

namespace moe::parent {
namespace {

constexpr char const* LEDGER_PICKER_ACTIVE_PROMPT = "Ledger (Active)> ";
constexpr char const* LEDGER_PICKER_ALL_PROMPT = "Ledger (All)> ";
constexpr char const* LEDGER_EMPTY_PLACEHOLDER = "(no ledger items in this view)";

std::size_t index_for_item(std::vector<LedgerPickerRow> const& rows,
                           std::optional<LedgerItemId> const& item_id) {
  if (!item_id.has_value()) {
    return 0U;
  }
  for (std::size_t index = 0U; index < rows.size(); ++index) {
    if (rows[index].id == *item_id) {
      return index;
    }
  }
  return 0U;
}

std::string format_picker_line(LedgerItem const& item,
                               std::map<std::string, std::string> const& repository_nicknames) {
  std::string line;
  line.append(item.id.value());
  line.append("  [");
  line.append(ledger_status_display_label(item.status));
  line.push_back(']');
  if (LedgerPrioritySummary const priority = summarize_ledger_priority(item.priority_scores);
      priority.has_score()) {
    line.append(" [P:");
    line.append(format_ledger_priority_score(priority));
    line.push_back(']');
  }
  if (!item.created_by.empty()) {
    line.append(" (");
    line.append(item.created_by);
    line.push_back(')');
  }
  if (!item.repository_root.empty()) {
    std::string repo_name;
    if (auto const nick = repository_nicknames.find(item.repository_root);
        nick != repository_nicknames.end() && !nick->second.empty()) {
      repo_name = nick->second;
    } else {
      repo_name = std::filesystem::path(item.repository_root).filename().string();
    }
    if (!repo_name.empty()) {
      line.append(" [");
      line.append(repo_name);
      line.push_back(']');
    }
  }
  line.append(" | ");
  line.append(item.title);
  for (std::string const& tag : item.tags) {
    line.append(" #");
    line.append(tag);
  }
  return line;
}

}  // namespace

std::vector<LedgerPickerRow> build_ledger_picker_rows(
    LedgerManager const& manager, LedgerPickerView const view,
    std::map<std::string, std::string> const& repository_nicknames) {
  std::vector<LedgerPickerRow> rows;
  for (LedgerItem const& item : manager.items()) {
    if (view == LedgerPickerView::ACTIVE && item.status != LedgerItemStatus::OPEN &&
        item.status != LedgerItemStatus::IN_PROGRESS) {
      continue;
    }
    rows.push_back(LedgerPickerRow{
        .id = item.id,
        .display_line = format_picker_line(item, repository_nicknames),
    });
  }
  return rows;
}

int run_ledger_preview_command(std::filesystem::path const& store_directory,
                               std::string_view const item_id) {
  if (item_id.empty()) {
    return 0;
  }
  try {
    LedgerStore const store(store_directory);
    std::optional<LedgerItem> matched;
    {
      LedgerStore::ScopedLock const lock = store.lock_shared();
      LedgerStoreSnapshot const snapshot = store.load();
      for (LedgerItem const& item : snapshot.items) {
        if (item.id.value() == item_id) {
          matched = item;
          break;
        }
      }
    }
    if (!matched.has_value()) {
      return 0;
    }
    std::cout << matched->id.value() << " [" << ledger_status_display_label(matched->status) << "] "
              << matched->title << '\n';
    std::cout << "Author: " << (matched->created_by.empty() ? "user" : matched->created_by) << '\n';
    if (LedgerPrioritySummary const priority = summarize_ledger_priority(matched->priority_scores);
        priority.has_score()) {
      std::cout << "Priority: " << format_ledger_priority_score(priority) << " (";
      std::vector<LedgerPriorityScoreEntry> const ordered =
          ordered_ledger_priority_scores(matched->priority_scores);
      for (std::size_t idx = 0U; idx < ordered.size(); ++idx) {
        if (idx > 0U) {
          std::cout << ", ";
        }
        std::cout << ordered[idx].scorer << ": " << ordered[idx].score.value();
      }
      std::cout << ")\n";
    }
    std::cout << "Repo:   "
              << (matched->repository_root.empty() ? "Global" : matched->repository_root) << '\n';
    std::cout << "Branch: " << suggest_ledger_branch_name(*matched) << '\n';
    if (!matched->tags.empty()) {
      std::cout << "Tags:   ";
      for (std::size_t idx = 0U; idx < matched->tags.size(); ++idx) {
        if (idx > 0U) {
          std::cout << ", ";
        }
        std::cout << '#' << matched->tags[idx];
      }
      std::cout << '\n';
    }
    if (matched->dispatched_provider.has_value() || matched->linked_tray_key.has_value()) {
      std::cout << "Linked: ";
      if (matched->dispatched_provider.has_value()) {
        std::cout << *matched->dispatched_provider;
        if (matched->linked_tray_key.has_value()) {
          std::cout << " @ ";
        }
      }
      if (matched->linked_tray_key.has_value()) {
        std::cout << *matched->linked_tray_key;
      }
      if (matched->linked_session_id.has_value()) {
        std::cout << " (" << *matched->linked_session_id << ')';
      }
      std::cout << '\n';
    }
    if (!matched->details.empty()) {
      std::cout << "\n" << matched->details << '\n';
    }
  } catch (std::exception const&) {
    return 0;
  }
  return 0;
}

std::unique_ptr<LedgerOverlay> LedgerOverlay::start(
    std::string fzf_executable, LedgerPickerView const view, std::vector<LedgerPickerRow> rows,
    base::TerminalSize const parent_size, std::optional<LedgerItemId> const& initial_item_id,
    std::string preview_command) {
  return std::unique_ptr<LedgerOverlay>(
      new LedgerOverlay(std::move(fzf_executable), view, std::move(rows), parent_size,
                        initial_item_id, std::move(preview_command)));
}

LedgerOverlay::LedgerOverlay(std::string fzf_executable, LedgerPickerView const view,
                             std::vector<LedgerPickerRow> rows,
                             base::TerminalSize const parent_size,
                             std::optional<LedgerItemId> const& initial_item_id,
                             std::string preview_command)
    : fzf_path(std::move(fzf_executable)),
      current_view(view),
      current_rows(std::move(rows)),
      current_size(parent_size),
      current_preview_command(std::move(preview_command)) {
  start_picker(initial_item_id);
}

LedgerOverlay::~LedgerOverlay() = default;

void LedgerOverlay::start_picker(std::optional<LedgerItemId> const& preferred_item_id) {
  std::vector<std::filesystem::path> candidates;
  bool const has_rows = !current_rows.empty();
  if (!has_rows) {
    candidates.emplace_back(LEDGER_EMPTY_PLACEHOLDER);
  } else {
    candidates.reserve(current_rows.size());
    for (LedgerPickerRow const& row : current_rows) {
      candidates.emplace_back(row.id.value() + "\t" + row.display_line);
    }
  }
  std::size_t const initial_index = index_for_item(current_rows, preferred_item_id);
  std::string const preview = has_rows ? current_preview_command : std::string{};
  std::string_view const prompt = current_view == LedgerPickerView::ACTIVE
                                      ? LEDGER_PICKER_ACTIVE_PROMPT
                                      : LEDGER_PICKER_ALL_PROMPT;
  picker = PathPickerOverlay::start(fzf_path, candidates, std::string(prompt), current_size,
                                    initial_index, preview, has_rows);
}

void LedgerOverlay::write_input(std::string_view const bytes) {
  if (picker != nullptr) {
    picker->write_input(bytes);
  }
}

bool LedgerOverlay::read_process_output() {
  return picker != nullptr && picker->read_process_output();
}

bool LedgerOverlay::refresh_process_state() {
  return picker != nullptr && picker->refresh_process_state();
}

void LedgerOverlay::resize(base::TerminalSize const size) {
  current_size = size;
  if (picker != nullptr) {
    picker->resize(size);
  }
}

std::optional<base::FileDescriptor> LedgerOverlay::process_file_descriptor() const {
  return picker != nullptr ? picker->process_file_descriptor() : std::nullopt;
}

std::string LedgerOverlay::redraw_output() const {
  return picker != nullptr ? picker->redraw_output() : std::string{};
}

void LedgerOverlay::reload(LedgerPickerView const view, std::vector<LedgerPickerRow> rows,
                           std::optional<LedgerItemId> const& preferred_item_id,
                           std::string preview_command) {
  std::optional<LedgerItemId> const keep =
      preferred_item_id.has_value() ? preferred_item_id : highlighted_item_id();
  current_view = view;
  current_rows = std::move(rows);
  if (!preview_command.empty()) {
    current_preview_command = std::move(preview_command);
  }
  start_picker(keep);
}

bool LedgerOverlay::finished() const noexcept { return picker != nullptr && picker->finished(); }

int LedgerOverlay::opaque_region_start_row() const noexcept {
  return picker != nullptr ? picker->available_region_above().rows : 0;
}

std::optional<LedgerItemId> LedgerOverlay::selected_item_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->selected_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return std::nullopt;
  }
  return current_rows[*index].id;
}

std::optional<LedgerItemId> LedgerOverlay::highlighted_item_id() const {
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
