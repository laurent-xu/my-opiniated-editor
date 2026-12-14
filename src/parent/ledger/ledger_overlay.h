#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/parent/ledger/ledger_types.h"
#include "src/parent/overlay/overlay.h"

namespace moe::parent {

class LedgerManager;
class PathPickerOverlay;

enum class LedgerPickerView : std::uint8_t {
  ACTIVE,
  ALL,
};

[[nodiscard]] constexpr std::string_view ledger_picker_view_wire_name(
    LedgerPickerView const view) noexcept {
  switch (view) {
    case LedgerPickerView::ACTIVE:
      return "active";
    case LedgerPickerView::ALL:
      return "all";
  }
  return "active";
}

struct LedgerPickerRow {
  LedgerItemId id;
  std::string display_line;
};

[[nodiscard]] std::vector<LedgerPickerRow> build_ledger_picker_rows(
    LedgerManager const& manager, LedgerPickerView view,
    std::map<std::string, std::string> const& repository_nicknames = {});

int run_ledger_preview_command(std::filesystem::path const& store_directory,
                               std::string_view item_id);

class LedgerOverlay : public Overlay {
 public:
  [[nodiscard]] static std::unique_ptr<LedgerOverlay> start(
      std::string fzf_executable, LedgerPickerView view, std::vector<LedgerPickerRow> rows,
      base::TerminalSize parent_size,
      std::optional<LedgerItemId> const& initial_item_id = std::nullopt,
      std::string preview_command = {});

  LedgerOverlay(LedgerOverlay const&) = delete;
  LedgerOverlay& operator=(LedgerOverlay const&) = delete;
  ~LedgerOverlay() override;

  void write_input(std::string_view bytes) override;
  [[nodiscard]] bool read_process_output() override;
  [[nodiscard]] bool refresh_process_state() override;
  void resize(base::TerminalSize size) override;
  [[nodiscard]] std::optional<base::FileDescriptor> process_file_descriptor() const override;
  [[nodiscard]] std::string redraw_output() const override;

  void reload(LedgerPickerView view, std::vector<LedgerPickerRow> rows,
              std::optional<LedgerItemId> const& preferred_item_id = std::nullopt,
              std::string preview_command = {});

  [[nodiscard]] LedgerPickerView view() const noexcept { return current_view; }
  [[nodiscard]] int opaque_region_start_row() const noexcept;
  [[nodiscard]] bool finished() const noexcept;
  [[nodiscard]] std::optional<LedgerItemId> selected_item_id() const;
  [[nodiscard]] std::optional<LedgerItemId> highlighted_item_id() const;

 private:
  LedgerOverlay(std::string fzf_executable, LedgerPickerView view,
                std::vector<LedgerPickerRow> rows, base::TerminalSize parent_size,
                std::optional<LedgerItemId> const& initial_item_id, std::string preview_command);

  void start_picker(std::optional<LedgerItemId> const& preferred_item_id);

  std::string fzf_path;
  LedgerPickerView current_view;
  std::vector<LedgerPickerRow> current_rows;
  base::TerminalSize current_size;
  std::string current_preview_command;
  std::unique_ptr<PathPickerOverlay> picker;
};

}  // namespace moe::parent
