#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/process_id.h"
#include "src/base/terminal_size.h"
#include "src/parent/pane/pane_layout.h"
#include "src/parent/pane/pane_move_session.h"
#include "src/parent/pane/pane_navigation.h"
#include "src/parent/pane/pane_selection.h"
#include "src/parent/terminal/screen/terminal_position.h"
#include "src/parent/tray/tray_config.h"
#include "src/parent/tray/tray_id.h"
#include "src/parent/tray/tray_number.h"
#include "src/parent/tray/tray_output_source.h"
#include "src/parent/tray/tray_snapshot.h"

namespace moe::parent {

class Tray;
class WorktreeManagementOverlay;

struct TrayPanePreview {
  TrayId const& tray_id;
  TerminalPosition origin;
  base::TerminalSize size;
  PaneLayout const& layout;
  PaneId focused_pane;
  bool maximized;
};

struct TrayPaneViewState {
  TrayId tray_id;
  PaneLayout const* layout;
  PaneId focused_pane;
  bool maximized;
};

class TrayManager {
 public:
  static std::unique_ptr<TrayManager> start(TrayConfig config);

  TrayManager(TrayManager const&) = delete;
  TrayManager& operator=(TrayManager const&) = delete;
  ~TrayManager();

  void write_input(std::string_view bytes);
  [[nodiscard]] bool write_pane_input(std::string_view tray_key, PaneId pane_id,
                                      std::string_view bytes);
  [[nodiscard]] std::optional<std::size_t> write_pane_input_nonblocking_chunk(
      std::string_view tray_key, PaneId pane_id, std::string_view bytes);
  [[nodiscard]] std::optional<std::string> build_pane_paste_payload(std::string_view tray_key,
                                                                    PaneId pane_id,
                                                                    std::string_view text) const;
  [[nodiscard]] bool paste_text_to_pane(std::string_view tray_key, PaneId pane_id,
                                        std::string_view text);
  [[nodiscard]] bool pane_bracketed_paste_enabled(std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] std::optional<std::string> read_active_output();
  [[nodiscard]] std::optional<std::string> read_output(TrayId const& id);
  [[nodiscard]] std::optional<std::string> read_output(TrayId const& id, PaneId pane_id);
  [[nodiscard]] bool active_pane_output_can_passthrough(PaneId pane_id) const;
  [[nodiscard]] std::string active_redraw_output() const;
  void resize_active(base::TerminalSize size);
  [[nodiscard]] bool resize_pane_viewport(std::string_view tray_key, PaneId pane_id,
                                          base::TerminalSize size);
  [[nodiscard]] std::optional<base::TerminalSize> pane_size(std::string_view tray_key,
                                                            PaneId pane_id) const;
  [[nodiscard]] std::optional<std::string> pane_snapshot(std::string_view tray_key,
                                                         PaneId pane_id) const;
  [[nodiscard]] std::optional<std::string> pane_preview_output(
      std::string_view tray_key, PaneId pane_id, TerminalPosition origin,
      base::TerminalSize region_size) const;
  [[nodiscard]] PaneId split_active_focused_pane(PaneSplitAxis axis, PaneInsertion insertion);
  [[nodiscard]] std::optional<PaneId> split_tray_focused_pane(std::string_view tray_key,
                                                              PaneSplitAxis axis,
                                                              PaneInsertion insertion);
  [[nodiscard]] std::optional<PaneId> tray_focused_pane_id(std::string_view tray_key) const;
  [[nodiscard]] bool focus_active_pane(PaneId pane_id);
  [[nodiscard]] bool focus_active_pane_direction(PaneFocusDirection direction);
  [[nodiscard]] bool close_active_focused_pane();
  [[nodiscard]] bool toggle_active_focused_pane_maximized();
  [[nodiscard]] bool active_focused_pane_is_maximized() const;
  [[nodiscard]] bool toggle_active_pane_selection();
  [[nodiscard]] bool step_active_pane_selection(PaneFocusDirection direction);
  [[nodiscard]] bool promote_active_pane_selection();
  [[nodiscard]] bool descend_active_pane_selection();
  [[nodiscard]] bool resize_active_pane_selection(int delta_percentage);
  [[nodiscard]] bool equalize_active_pane_selection();
  [[nodiscard]] bool rotate_active_pane_level();
  [[nodiscard]] bool toggle_active_pane_move();
  [[nodiscard]] bool step_active_pane_move_target(PaneFocusDirection direction);
  [[nodiscard]] bool promote_active_pane_move_target();
  [[nodiscard]] bool descend_active_pane_move_target();
  [[nodiscard]] bool toggle_active_pane_move_swap();
  [[nodiscard]] bool set_active_pane_move_drop_direction(PaneDropDirection direction);
  [[nodiscard]] bool advance_active_pane_move();
  [[nodiscard]] std::optional<PaneMoveSession> const& active_pane_move_session() const;
  [[nodiscard]] std::optional<PaneSelection> const& active_pane_selection() const;
  [[nodiscard]] PaneLayout const& active_pane_layout() const;
  [[nodiscard]] PaneId active_focused_pane_id() const;
  [[nodiscard]] std::vector<PaneId> active_visible_pane_ids() const;
  [[nodiscard]] bool active_focused_pane_is_prompt_ready() const;
  [[nodiscard]] bool launch_command_in_pane(std::string_view tray_key, PaneId pane_id,
                                            std::vector<std::string> const& command);
  [[nodiscard]] bool pane_is_prompt_ready(std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] bool pane_has_foreground_process(std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] std::optional<base::ProcessId> pane_foreground_process_group(
      std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] std::optional<std::filesystem::path> pane_working_directory(
      std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] std::uint64_t pane_prompt_generation(std::string_view tray_key,
                                                     PaneId pane_id) const;
  [[nodiscard]] bool has_pane(std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] bool close_pane(std::string_view tray_key, PaneId pane_id);
  void interrupt_pane(std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] std::optional<base::ProcessId> terminate_pane_foreground(std::string_view tray_key,
                                                                         PaneId pane_id) const;
  [[nodiscard]] bool focus_tray_pane(std::string_view tray_key, PaneId pane_id);
  [[nodiscard]] std::optional<TraySnapshot> tray_snapshot(std::string_view tray_key) const;
  [[nodiscard]] std::vector<std::string> take_destroyed_tray_keys();
  [[nodiscard]] TraySnapshot switch_to(TrayNumber number);
  [[nodiscard]] TraySnapshot switch_to_worktree(std::filesystem::path const& path);
  [[nodiscard]] TraySnapshot open_in_background(TrayNumber number);
  [[nodiscard]] TraySnapshot open_worktree_in_background(std::filesystem::path const& path);
  [[nodiscard]] bool switch_to_previous();
  [[nodiscard]] bool destroy_tray(TrayId const& id);
  [[nodiscard]] bool destroy_exited_trays();
  [[nodiscard]] base::FileDescriptor active_content_file_descriptor() const;
  [[nodiscard]] TrayId active_id() const;
  [[nodiscard]] bool has_tray(TrayId const& id) const;
  [[nodiscard]] TraySnapshot active_snapshot() const;
  [[nodiscard]] std::vector<TraySnapshot> tray_snapshots() const;
  [[nodiscard]] std::vector<TrayPaneOutputSource> output_sources() const;
  void set_active_worktree_management_overlay(std::unique_ptr<WorktreeManagementOverlay> overlay);
  void clear_active_worktree_management_overlay();
  void clear_worktree_management_overlay(TrayId const& id);
  [[nodiscard]] WorktreeManagementOverlay* active_worktree_management_overlay();
  [[nodiscard]] WorktreeManagementOverlay const* active_worktree_management_overlay() const;
  [[nodiscard]] WorktreeManagementOverlay* worktree_management_overlay(TrayId const& id);
  [[nodiscard]] std::vector<TrayOutputSource> worktree_management_overlay_output_sources() const;
  [[nodiscard]] std::string active_worktree_management_overlay_redraw_output(
      bool include_ansi_tray_preview = true) const;
  [[nodiscard]] bool active_worktree_management_overlay_previews(TrayId const& id) const;
  [[nodiscard]] std::optional<TrayPanePreview> active_worktree_management_pane_preview() const;
  [[nodiscard]] std::optional<TrayPaneViewState> pane_view_state(TrayId const& id) const;
  [[nodiscard]] std::optional<TrayPaneViewState> pane_view_state(std::string_view tray_key) const;

 private:
  explicit TrayManager(TrayConfig config);

  [[nodiscard]] Tray const& active_tray() const;
  [[nodiscard]] Tray& mutable_active_tray();
  [[nodiscard]] Tray const& tray(TrayId const& id) const;
  [[nodiscard]] Tray const* find_tray(TrayId const& id) const;
  [[nodiscard]] Tray const* find_tray(std::string_view tray_key) const;
  [[nodiscard]] Tray* find_tray(std::string_view tray_key);
  [[nodiscard]] Tray& mutable_tray(TrayId const& id);
  [[nodiscard]] Tray& ensure_tray(TrayNumber number);
  [[nodiscard]] Tray& ensure_worktree_tray(std::filesystem::path const& root);
  [[nodiscard]] Tray const& worktree_tray(std::filesystem::path const& root) const;
  [[nodiscard]] Tray& mutable_worktree_tray(std::filesystem::path const& root);
  void refresh_active_overlay_session_trays();
  void record_tray_access(TrayId const& id);
  void activate_anonymous_tray_one();
  void activate_tray(Tray& tray);
  [[nodiscard]] PaneId allocate_pane_id();
  [[nodiscard]] static std::size_t tray_index(TrayNumber number);

  TrayConfig config;
  base::TerminalSize current_size;
  TrayId active_tray_id;
  std::optional<TrayId> previous_tray_id;
  PaneId::Value next_pane_value{1};
  std::array<std::unique_ptr<Tray>, TrayNumber::MAX_VALUE> anonymous_trays;
  std::map<std::filesystem::path, std::unique_ptr<Tray>> worktree_trays;
  std::vector<TrayId> recent_tray_ids;
  std::vector<std::string> destroyed_tray_keys;
};

}  // namespace moe::parent
