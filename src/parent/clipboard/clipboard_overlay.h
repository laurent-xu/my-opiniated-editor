#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/overlay/overlay.h"

namespace moe::parent {

class ClipboardManager;
class PathPickerOverlay;

struct ClipboardPickerRow {
  ClipboardEntryId id;
  std::string display_line;
};

[[nodiscard]] std::vector<ClipboardPickerRow> build_clipboard_picker_rows(
    ClipboardManager const& manager, ClipboardView view, std::int64_t now_ms);

int run_clipboard_preview_command(std::filesystem::path const& store_directory,
                                  std::string_view entry_id);

class ClipboardOverlay : public Overlay {
 public:
  [[nodiscard]] static std::unique_ptr<ClipboardOverlay> start(
      std::string fzf_executable, ClipboardView view, std::vector<ClipboardPickerRow> rows,
      base::TerminalSize parent_size,
      std::optional<ClipboardEntryId> const& initial_entry_id = std::nullopt,
      std::string preview_command = {});

  ClipboardOverlay(ClipboardOverlay const&) = delete;
  ClipboardOverlay& operator=(ClipboardOverlay const&) = delete;
  ~ClipboardOverlay() override;

  void write_input(std::string_view bytes) override;
  [[nodiscard]] bool read_process_output() override;
  [[nodiscard]] bool refresh_process_state() override;
  void resize(base::TerminalSize size) override;
  [[nodiscard]] std::optional<base::FileDescriptor> process_file_descriptor() const override;
  [[nodiscard]] std::string redraw_output() const override;

  void reload(ClipboardView view, std::vector<ClipboardPickerRow> rows,
              std::optional<ClipboardEntryId> const& preferred_entry_id = std::nullopt,
              std::string preview_command = {});

  [[nodiscard]] ClipboardView view() const noexcept { return current_view; }
  [[nodiscard]] int opaque_region_start_row() const noexcept;
  [[nodiscard]] bool finished() const noexcept;
  [[nodiscard]] std::optional<ClipboardEntryId> selected_entry_id() const;
  [[nodiscard]] std::optional<ClipboardEntryId> highlighted_entry_id() const;

 private:
  ClipboardOverlay(std::string fzf_executable, ClipboardView view,
                   std::vector<ClipboardPickerRow> rows, base::TerminalSize parent_size,
                   std::optional<ClipboardEntryId> const& initial_entry_id,
                   std::string preview_command);

  void start_picker(std::optional<ClipboardEntryId> const& preferred_entry_id);

  std::string fzf_path;
  ClipboardView current_view;
  std::vector<ClipboardPickerRow> current_rows;
  base::TerminalSize current_size;
  std::string current_preview_command;
  std::unique_ptr<PathPickerOverlay> picker;
};

}  // namespace moe::parent
