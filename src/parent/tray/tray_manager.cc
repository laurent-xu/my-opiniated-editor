#include "src/parent/tray/tray_manager.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/parent/tray/tray.h"
#include "src/parent/tray/tray_preview_renderer.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"

namespace moe::parent {
namespace {

bool has_git_marker(std::filesystem::path const& path) {
  std::error_code error;
  return std::filesystem::exists(path / ".git", error);
}

std::filesystem::path canonical_path(std::filesystem::path const& path) {
  std::error_code error;
  std::filesystem::path const canonical = std::filesystem::weakly_canonical(path, error);
  if (error != std::error_code{}) {
    throw std::invalid_argument("failed to resolve path: " + path.string());
  }
  return canonical;
}

std::filesystem::path worktree_root_for(std::filesystem::path const& path) {
  if (path.empty()) {
    throw std::invalid_argument("worktree path must not be empty");
  }

  std::filesystem::path current = canonical_path(path);
  if (!std::filesystem::is_directory(current)) {
    current = current.parent_path();
  }

  while (!current.empty()) {
    if (has_git_marker(current)) {
      return current;
    }
    if (current == current.root_path()) {
      break;
    }
    current = current.parent_path();
  }

  throw std::invalid_argument("path is not inside a git worktree: " + path.string());
}

}  // namespace

std::unique_ptr<TrayManager> TrayManager::start(TrayConfig config) {
  return std::unique_ptr<TrayManager>(new TrayManager(std::move(config)));
}

TrayManager::TrayManager(TrayConfig tray_config)
    : config(std::move(tray_config)),
      current_size(config.initial_size),
      active_tray_id(TrayId::anonymous(TrayNumber::one())) {
  if (config.command.empty()) {
    throw std::invalid_argument("tray manager command must not be empty");
  }
  static_cast<void>(ensure_tray(active_tray_id.anonymous_number()));
  record_tray_access(active_tray_id);
}

TrayManager::~TrayManager() = default;

void TrayManager::write_input(std::string_view const bytes) {
  mutable_active_tray().write_input(bytes);
}

bool TrayManager::write_pane_input(std::string_view const tray_key, PaneId const pane_id,
                                   std::string_view const bytes) {
  Tray* const target = find_tray(tray_key);
  return target != nullptr && target->write_input(pane_id, bytes);
}

std::optional<std::size_t> TrayManager::write_pane_input_nonblocking_chunk(
    std::string_view const tray_key, PaneId const pane_id, std::string_view const bytes) {
  Tray* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->write_input_nonblocking_chunk(pane_id, bytes);
}

std::optional<std::string> TrayManager::read_active_output() {
  return mutable_active_tray().read_output();
}

std::optional<std::string> TrayManager::read_output(TrayId const& id) {
  return mutable_tray(id).read_output();
}

std::optional<std::string> TrayManager::read_output(TrayId const& id, PaneId const pane_id) {
  Tray const* const existing = find_tray(id);
  if (existing == nullptr) {
    return std::nullopt;
  }
  return mutable_tray(id).read_output(pane_id);
}

bool TrayManager::active_pane_output_can_passthrough(PaneId const pane_id) const {
  return active_tray().can_passthrough_output(pane_id);
}

std::string TrayManager::active_redraw_output() const { return active_tray().redraw_output(); }

void TrayManager::resize_active(base::TerminalSize const size) {
  current_size = size;
  mutable_active_tray().resize(size);
}

bool TrayManager::resize_pane_viewport(std::string_view const tray_key, PaneId const pane_id,
                                       base::TerminalSize const size) {
  Tray* const target = find_tray(tray_key);
  if (target == nullptr) {
    return false;
  }
  return target->resize_pane_viewport(pane_id, size);
}

std::optional<base::TerminalSize> TrayManager::pane_size(std::string_view const tray_key,
                                                         PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->pane_size(pane_id);
}

std::optional<std::string> TrayManager::pane_snapshot(std::string_view const tray_key,
                                                      PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->pane_snapshot(pane_id);
}

std::optional<std::string> TrayManager::pane_preview_output(
    std::string_view const tray_key, PaneId const pane_id, TerminalPosition const origin,
    base::TerminalSize const region_size) const {
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->pane_preview_output(pane_id, origin, region_size);
}

PaneId TrayManager::split_active_focused_pane(PaneSplitAxis const axis,
                                              PaneInsertion const insertion) {
  return mutable_active_tray().split_focused_pane(axis, insertion);
}

std::optional<PaneId> TrayManager::split_tray_focused_pane(std::string_view const tray_key,
                                                           PaneSplitAxis const axis,
                                                           PaneInsertion const insertion) {
  Tray* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->split_focused_pane(axis, insertion);
}

std::optional<PaneId> TrayManager::tray_focused_pane_id(std::string_view const tray_key) const {
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->focused_pane_id();
}

bool TrayManager::focus_active_pane(PaneId const pane_id) {
  return mutable_active_tray().focus_pane(pane_id);
}

bool TrayManager::focus_active_pane_direction(PaneFocusDirection const direction) {
  return mutable_active_tray().focus_pane_direction(direction);
}

bool TrayManager::close_active_focused_pane() {
  if (active_tray().layout().leaf_nodes().size() > 1U) {
    return mutable_active_tray().close_focused_pane();
  }
  TrayId const closing_tray = active_tray_id;
  return destroy_tray(closing_tray);
}

bool TrayManager::toggle_active_focused_pane_maximized() {
  return mutable_active_tray().toggle_focused_pane_maximized();
}

bool TrayManager::active_focused_pane_is_maximized() const {
  return active_tray().focused_pane_is_maximized();
}

bool TrayManager::toggle_active_pane_selection() {
  return mutable_active_tray().toggle_pane_selection();
}

bool TrayManager::step_active_pane_selection(PaneFocusDirection const direction) {
  return mutable_active_tray().step_pane_selection(direction);
}

bool TrayManager::promote_active_pane_selection() {
  return mutable_active_tray().promote_pane_selection();
}

bool TrayManager::descend_active_pane_selection() {
  return mutable_active_tray().descend_pane_selection();
}

bool TrayManager::resize_active_pane_selection(int const delta_percentage) {
  return mutable_active_tray().resize_selected_panes(delta_percentage);
}

bool TrayManager::equalize_active_pane_selection() {
  return mutable_active_tray().equalize_selected_panes();
}

bool TrayManager::rotate_active_pane_level() {
  return mutable_active_tray().rotate_selected_pane_level();
}

bool TrayManager::toggle_active_pane_move() { return mutable_active_tray().toggle_pane_move(); }

bool TrayManager::step_active_pane_move_target(PaneFocusDirection const direction) {
  return mutable_active_tray().step_pane_move_target(direction);
}

bool TrayManager::promote_active_pane_move_target() {
  return mutable_active_tray().promote_pane_move_target();
}

bool TrayManager::descend_active_pane_move_target() {
  return mutable_active_tray().descend_pane_move_target();
}

bool TrayManager::toggle_active_pane_move_swap() {
  return mutable_active_tray().toggle_pane_move_swap();
}

bool TrayManager::set_active_pane_move_drop_direction(PaneDropDirection const direction) {
  return mutable_active_tray().set_pane_move_drop_direction(direction);
}

bool TrayManager::advance_active_pane_move() { return mutable_active_tray().advance_pane_move(); }

std::optional<PaneMoveSession> const& TrayManager::active_pane_move_session() const {
  return active_tray().move_session();
}

std::optional<PaneSelection> const& TrayManager::active_pane_selection() const {
  return active_tray().selection();
}

PaneLayout const& TrayManager::active_pane_layout() const { return active_tray().layout(); }

PaneId TrayManager::active_focused_pane_id() const { return active_tray().focused_pane_id(); }

std::vector<PaneId> TrayManager::active_visible_pane_ids() const {
  return active_tray().visible_pane_ids();
}

bool TrayManager::active_focused_pane_is_prompt_ready() const {
  Tray const& current = active_tray();
  return current.is_pane_prompt_ready(current.focused_pane_id());
}

bool TrayManager::launch_command_in_pane(std::string_view const tray_key, PaneId const pane_id,
                                         std::vector<std::string> const& command) {
  Tray* const target = find_tray(tray_key);
  return target != nullptr && target->launch_command_in_pane(pane_id, command);
}

bool TrayManager::pane_is_prompt_ready(std::string_view const tray_key,
                                       PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr && target->is_pane_prompt_ready(pane_id);
}

bool TrayManager::pane_bracketed_paste_enabled(std::string_view const tray_key,
                                               PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr && target->pane_bracketed_paste_enabled(pane_id);
}

std::optional<std::string> TrayManager::build_pane_paste_payload(
    std::string_view const tray_key, PaneId const pane_id, std::string_view const text) const {
  if (text.empty()) {
    return std::nullopt;
  }
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr || !target->has_pane(pane_id)) {
    return std::nullopt;
  }
  if (!target->pane_bracketed_paste_enabled(pane_id)) {
    return std::string(text);
  }
  constexpr std::string_view END_BRACKET = "\x1b[201~";
  std::string payload;
  payload.reserve(text.size() + 12U);
  payload.append("\x1b[200~");
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t const found = text.find(END_BRACKET, pos);
    if (found == std::string_view::npos) {
      payload.append(text.substr(pos));
      break;
    }
    payload.append(text.substr(pos, found - pos));
    pos = found + END_BRACKET.size();
  }
  payload.append(END_BRACKET);
  return payload;
}

bool TrayManager::paste_text_to_pane(std::string_view const tray_key, PaneId const pane_id,
                                     std::string_view const text) {
  std::optional<std::string> const payload = build_pane_paste_payload(tray_key, pane_id, text);
  if (!payload.has_value()) {
    return false;
  }
  Tray* const target = find_tray(tray_key);
  return target != nullptr && target->write_input(pane_id, *payload);
}

bool TrayManager::pane_has_foreground_process(std::string_view const tray_key,
                                              PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr && target->pane_has_foreground_process(pane_id);
}

std::optional<base::ProcessId> TrayManager::pane_foreground_process_group(
    std::string_view const tray_key, PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr ? target->pane_foreground_process_group(pane_id) : std::nullopt;
}

std::optional<std::filesystem::path> TrayManager::pane_working_directory(
    std::string_view const tray_key, PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr ? target->pane_working_directory(pane_id) : std::nullopt;
}

std::uint64_t TrayManager::pane_prompt_generation(std::string_view const tray_key,
                                                  PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr ? target->pane_prompt_generation(pane_id) : 0U;
}

bool TrayManager::has_pane(std::string_view const tray_key, PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr && target->has_pane(pane_id);
}

bool TrayManager::close_pane(std::string_view const tray_key, PaneId const pane_id) {
  Tray* const target = find_tray(tray_key);
  return target != nullptr && target->close_pane(pane_id);
}

void TrayManager::interrupt_pane(std::string_view const tray_key, PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  if (target != nullptr) {
    target->interrupt_pane(pane_id);
  }
}

std::optional<base::ProcessId> TrayManager::terminate_pane_foreground(
    std::string_view const tray_key, PaneId const pane_id) const {
  Tray const* const target = find_tray(tray_key);
  return target != nullptr ? target->terminate_pane_foreground(pane_id) : std::nullopt;
}

bool TrayManager::focus_tray_pane(std::string_view const tray_key, PaneId const pane_id) {
  Tray* const target = find_tray(tray_key);
  if (target == nullptr || !target->has_pane(pane_id)) {
    return false;
  }
  activate_tray(*target);
  return target->focus_pane(pane_id);
}

std::optional<TraySnapshot> TrayManager::tray_snapshot(std::string_view const tray_key) const {
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return target->snapshot();
}

std::vector<std::string> TrayManager::take_destroyed_tray_keys() {
  std::vector<std::string> keys = std::move(destroyed_tray_keys);
  destroyed_tray_keys.clear();
  return keys;
}

TraySnapshot TrayManager::switch_to(TrayNumber const number) {
  Tray& tray = ensure_tray(number);
  activate_tray(tray);
  return tray.snapshot();
}

TraySnapshot TrayManager::switch_to_worktree(std::filesystem::path const& path) {
  std::filesystem::path const root = worktree_root_for(path);
  Tray& tray = ensure_worktree_tray(root);
  activate_tray(tray);
  return tray.snapshot();
}

TraySnapshot TrayManager::open_in_background(TrayNumber const number) {
  Tray& tray = ensure_tray(number);
  if (std::ranges::find(recent_tray_ids, tray.id()) == recent_tray_ids.end()) {
    recent_tray_ids.push_back(tray.id());
  }
  refresh_active_overlay_session_trays();
  return tray.snapshot();
}

TraySnapshot TrayManager::open_worktree_in_background(std::filesystem::path const& path) {
  std::filesystem::path const root = worktree_root_for(path);
  Tray& tray = ensure_worktree_tray(root);
  if (std::ranges::find(recent_tray_ids, tray.id()) == recent_tray_ids.end()) {
    recent_tray_ids.push_back(tray.id());
  }
  refresh_active_overlay_session_trays();
  return tray.snapshot();
}

bool TrayManager::switch_to_previous() {
  if (!previous_tray_id.has_value()) {
    return false;
  }
  activate_tray(mutable_tray(*previous_tray_id));
  return true;
}

bool TrayManager::destroy_tray(TrayId const& id) {
  bool destroyed = false;
  if (id.kind() == TrayIdKind::ANONYMOUS) {
    std::unique_ptr<Tray>& tray = anonymous_trays.at(tray_index(id.anonymous_number()));
    destroyed = tray != nullptr;
    tray.reset();
  } else {
    destroyed = worktree_trays.erase(id.worktree_root()) != 0U;
  }

  if (!destroyed) {
    return false;
  }
  std::erase(recent_tray_ids, id);
  destroyed_tray_keys.push_back(id.key());
  if (previous_tray_id == id) {
    previous_tray_id.reset();
  }
  if (id == active_tray_id) {
    activate_anonymous_tray_one();
    if (previous_tray_id == active_tray_id) {
      previous_tray_id.reset();
    }
  }
  refresh_active_overlay_session_trays();
  return true;
}

bool TrayManager::destroy_exited_trays() {
  std::vector<TrayId> exited;
  bool changed = false;
  for (std::unique_ptr<Tray> const& tray : anonymous_trays) {
    if (tray != nullptr) {
      TrayExitUpdate const update = tray->reap_exited_panes();
      changed = update.changed || changed;
      if (update.tray_exit_status.has_value()) {
        exited.push_back(tray->id());
      }
    }
  }
  for (auto const& entry : worktree_trays) {
    TrayExitUpdate const update = entry.second->reap_exited_panes();
    changed = update.changed || changed;
    if (update.tray_exit_status.has_value()) {
      exited.push_back(entry.second->id());
    }
  }

  for (TrayId const& id : exited) {
    static_cast<void>(destroy_tray(id));
  }
  return changed;
}

base::FileDescriptor TrayManager::active_content_file_descriptor() const {
  return active_tray().file_descriptor();
}

TrayId TrayManager::active_id() const { return active_tray_id; }

bool TrayManager::has_tray(TrayId const& id) const { return find_tray(id) != nullptr; }

TraySnapshot TrayManager::active_snapshot() const { return active_tray().snapshot(); }

std::vector<TraySnapshot> TrayManager::tray_snapshots() const {
  std::vector<TraySnapshot> snapshots;
  snapshots.reserve(recent_tray_ids.size());
  for (TrayId const& id : recent_tray_ids) {
    Tray const* const existing = find_tray(id);
    if (existing != nullptr) {
      snapshots.push_back(existing->snapshot());
    }
  }
  return snapshots;
}

std::vector<TrayPaneOutputSource> TrayManager::output_sources() const {
  std::vector<TrayPaneOutputSource> sources;
  for (std::unique_ptr<Tray> const& tray : anonymous_trays) {
    if (tray != nullptr) {
      std::vector<TrayPaneOutputSource> tray_sources = tray->output_sources();
      sources.insert(sources.end(), tray_sources.begin(), tray_sources.end());
    }
  }
  for (auto const& entry : worktree_trays) {
    std::vector<TrayPaneOutputSource> tray_sources = entry.second->output_sources();
    sources.insert(sources.end(), tray_sources.begin(), tray_sources.end());
  }
  return sources;
}

void TrayManager::set_active_worktree_management_overlay(
    std::unique_ptr<WorktreeManagementOverlay> overlay) {
  mutable_active_tray().set_worktree_management_overlay(std::move(overlay));
}

void TrayManager::clear_active_worktree_management_overlay() {
  mutable_active_tray().clear_worktree_management_overlay();
}

void TrayManager::clear_worktree_management_overlay(TrayId const& id) {
  mutable_tray(id).clear_worktree_management_overlay();
}

WorktreeManagementOverlay* TrayManager::active_worktree_management_overlay() {
  return mutable_active_tray().worktree_management_overlay();
}

WorktreeManagementOverlay const* TrayManager::active_worktree_management_overlay() const {
  return active_tray().worktree_management_overlay();
}

WorktreeManagementOverlay* TrayManager::worktree_management_overlay(TrayId const& id) {
  return mutable_tray(id).worktree_management_overlay();
}

std::vector<TrayOutputSource> TrayManager::worktree_management_overlay_output_sources() const {
  std::vector<TrayOutputSource> sources;
  auto const append_source = [&sources](Tray const& tray) {
    WorktreeManagementOverlay const* const overlay = tray.worktree_management_overlay();
    if (overlay == nullptr) {
      return;
    }
    std::optional<base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
    if (descriptor.has_value()) {
      sources.push_back(TrayOutputSource{.tray_id = tray.id(), .file_descriptor = *descriptor});
    }
  };

  for (std::unique_ptr<Tray> const& tray : anonymous_trays) {
    if (tray != nullptr) {
      append_source(*tray);
    }
  }
  for (auto const& entry : worktree_trays) {
    append_source(*entry.second);
  }
  return sources;
}

std::string TrayManager::active_worktree_management_overlay_redraw_output(
    bool const include_ansi_tray_preview) const {
  WorktreeManagementOverlay const* const overlay = active_worktree_management_overlay();
  if (overlay == nullptr) {
    return {};
  }

  std::string output;
  std::optional<TrayPreviewRequest> const preview = overlay->preview_request();
  if (preview.has_value()) {
    Tray const* const previewed_tray = find_tray(preview->tray_id);
    output = include_ansi_tray_preview || previewed_tray == nullptr
                 ? render_tray_preview(*preview, previewed_tray)
                 : render_tray_preview_header(*preview);
  }
  output += overlay->redraw_output();
  return output;
}

bool TrayManager::active_worktree_management_overlay_previews(TrayId const& id) const {
  WorktreeManagementOverlay const* const overlay = active_worktree_management_overlay();
  if (overlay == nullptr) {
    return false;
  }
  std::optional<TrayPreviewRequest> const preview = overlay->preview_request();
  return preview.has_value() && preview->tray_id == id;
}

std::optional<TrayPanePreview> TrayManager::active_worktree_management_pane_preview() const {
  WorktreeManagementOverlay const* const overlay = active_worktree_management_overlay();
  if (overlay == nullptr) {
    return std::nullopt;
  }
  std::optional<TrayPreviewRequest> const preview = overlay->preview_request();
  if (!preview.has_value() || preview->size.rows <= 1 || preview->size.cols <= 0) {
    return std::nullopt;
  }
  Tray const* const previewed_tray = find_tray(preview->tray_id);
  if (previewed_tray == nullptr) {
    return std::nullopt;
  }
  return TrayPanePreview{
      .tray_id = previewed_tray->id(),
      .origin = {.row = preview->origin.row + 1, .column = preview->origin.column},
      .size = {.rows = preview->size.rows - 1, .cols = preview->size.cols},
      .layout = previewed_tray->layout(),
      .focused_pane = previewed_tray->focused_pane_id(),
      .maximized = previewed_tray->focused_pane_is_maximized(),
  };
}

std::optional<TrayPaneViewState> TrayManager::pane_view_state(TrayId const& id) const {
  Tray const* const target = find_tray(id);
  if (target == nullptr) {
    return std::nullopt;
  }
  return TrayPaneViewState{
      .tray_id = target->id(),
      .layout = &target->layout(),
      .focused_pane = target->focused_pane_id(),
      .maximized = target->focused_pane_is_maximized(),
  };
}

std::optional<TrayPaneViewState> TrayManager::pane_view_state(
    std::string_view const tray_key) const {
  Tray const* const target = find_tray(tray_key);
  if (target == nullptr) {
    return std::nullopt;
  }
  return TrayPaneViewState{
      .tray_id = target->id(),
      .layout = &target->layout(),
      .focused_pane = target->focused_pane_id(),
      .maximized = target->focused_pane_is_maximized(),
  };
}

Tray const& TrayManager::active_tray() const { return tray(active_tray_id); }

Tray& TrayManager::mutable_active_tray() { return mutable_tray(active_tray_id); }

Tray const& TrayManager::tray(TrayId const& id) const {
  if (id.kind() == TrayIdKind::WORKTREE) {
    return worktree_tray(id.worktree_root());
  }

  std::unique_ptr<Tray> const& tray = anonymous_trays.at(tray_index(id.anonymous_number()));
  if (tray == nullptr) {
    throw std::logic_error("requested anonymous tray is missing");
  }
  return *tray;
}

Tray const* TrayManager::find_tray(TrayId const& id) const {
  if (id.kind() == TrayIdKind::WORKTREE) {
    auto const iterator = worktree_trays.find(id.worktree_root());
    return iterator == worktree_trays.end() ? nullptr : iterator->second.get();
  }

  std::unique_ptr<Tray> const& candidate = anonymous_trays.at(tray_index(id.anonymous_number()));
  return candidate.get();
}

Tray const* TrayManager::find_tray(std::string_view const tray_key) const {
  for (std::unique_ptr<Tray> const& candidate : anonymous_trays) {
    if (candidate != nullptr && candidate->id().key() == tray_key) {
      return candidate.get();
    }
  }
  for (auto const& entry : worktree_trays) {
    if (entry.second->id().key() == tray_key) {
      return entry.second.get();
    }
  }
  return nullptr;
}

Tray* TrayManager::find_tray(std::string_view const tray_key) {
  return const_cast<Tray*>(std::as_const(*this).find_tray(tray_key));
}

Tray& TrayManager::mutable_tray(TrayId const& id) {
  if (id.kind() == TrayIdKind::WORKTREE) {
    return mutable_worktree_tray(id.worktree_root());
  }

  std::unique_ptr<Tray>& tray = anonymous_trays.at(tray_index(id.anonymous_number()));
  if (tray == nullptr) {
    throw std::logic_error("requested anonymous tray is missing");
  }
  return *tray;
}

Tray& TrayManager::ensure_tray(TrayNumber const number) {
  std::unique_ptr<Tray>& tray = anonymous_trays.at(tray_index(number));
  if (tray == nullptr) {
    tray = Tray::start(TrayId::anonymous(number),
                       TrayConfig{
                           .command = config.command,
                           .working_directory = config.working_directory,
                           .initial_size = current_size,
                           .estimate_layout_sizes = config.estimate_layout_sizes,
                           .shell_environment = config.shell_environment,
                       },
                       [this] { return allocate_pane_id(); });
  }
  return *tray;
}

Tray& TrayManager::ensure_worktree_tray(std::filesystem::path const& root) {
  auto iterator = worktree_trays.find(root);
  if (iterator == worktree_trays.end()) {
    iterator =
        worktree_trays
            .emplace(root, Tray::start(TrayId::worktree(root),
                                       TrayConfig{
                                           .command = config.command,
                                           .working_directory = root,
                                           .initial_size = current_size,
                                           .estimate_layout_sizes = config.estimate_layout_sizes,
                                           .shell_environment = config.shell_environment,
                                       },
                                       [this] { return allocate_pane_id(); }))
            .first;
  }
  return *iterator->second;
}

Tray const& TrayManager::worktree_tray(std::filesystem::path const& root) const {
  auto const iterator = worktree_trays.find(root);
  if (iterator == worktree_trays.end()) {
    throw std::logic_error("requested worktree tray is missing");
  }
  return *iterator->second;
}

Tray& TrayManager::mutable_worktree_tray(std::filesystem::path const& root) {
  auto const iterator = worktree_trays.find(root);
  if (iterator == worktree_trays.end()) {
    throw std::logic_error("requested worktree tray is missing");
  }
  return *iterator->second;
}

void TrayManager::refresh_active_overlay_session_trays() {
  WorktreeManagementOverlay* const overlay = active_worktree_management_overlay();
  if (overlay != nullptr) {
    overlay->update_session_trays(tray_snapshots());
  }
}

void TrayManager::record_tray_access(TrayId const& id) {
  if (!recent_tray_ids.empty() && recent_tray_ids.front() == id) {
    return;
  }
  std::erase(recent_tray_ids, id);
  recent_tray_ids.insert(recent_tray_ids.begin(), id);
}

void TrayManager::activate_anonymous_tray_one() {
  active_tray_id = TrayId::anonymous(TrayNumber::one());
  Tray& tray = ensure_tray(TrayNumber::one());
  record_tray_access(tray.id());
  tray.resize(current_size);
}

void TrayManager::activate_tray(Tray& tray) {
  if (tray.id() != active_tray_id) {
    previous_tray_id = active_tray_id;
    active_tray_id = tray.id();
  }
  record_tray_access(tray.id());
  tray.resize(current_size);
  refresh_active_overlay_session_trays();
}

PaneId TrayManager::allocate_pane_id() {
  if (next_pane_value == 0 || next_pane_value == std::numeric_limits<PaneId::Value>::max()) {
    throw std::overflow_error("tray manager exhausted pane ids");
  }
  std::optional<PaneId> const pane_id = PaneId::from_value(next_pane_value);
  if (!pane_id.has_value()) {
    throw std::logic_error("pane id cannot be zero");
  }
  ++next_pane_value;
  return *pane_id;
}

std::size_t TrayManager::tray_index(TrayNumber const number) {
  return static_cast<std::size_t>(number.value() - TrayNumber::MIN_VALUE);
}

}  // namespace moe::parent
