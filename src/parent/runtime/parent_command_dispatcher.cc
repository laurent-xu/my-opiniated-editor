#include "src/parent/runtime/parent_command_dispatcher.h"

#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "src/parent/tray/tray_action_kind.h"
#include "src/parent/tray/tray_action_request.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/removal/worktree_removal_request.h"
#include "src/parent/worktree/removal/worktree_remover.h"

namespace moe::parent {
namespace {

std::string_view overlay_navigation_sequence(OverlayNavigation const navigation) {
  switch (navigation) {
    case OverlayNavigation::UP:
      return "\x1b[A";
    case OverlayNavigation::DOWN:
      return "\x1b[B";
    case OverlayNavigation::RIGHT:
      return "\x1b[C";
    case OverlayNavigation::LEFT:
      return "\x1b[D";
    case OverlayNavigation::ENTER:
      return "\r";
    case OverlayNavigation::TAB:
    case OverlayNavigation::BACKTAB:
      break;
  }
  return {};
}

std::optional<PaneFocusDirection> pane_focus_direction(PaneCommandAction const action) {
  switch (action) {
    case PaneCommandAction::UP:
      return PaneFocusDirection::UP;
    case PaneCommandAction::DOWN:
      return PaneFocusDirection::DOWN;
    case PaneCommandAction::LEFT:
      return PaneFocusDirection::LEFT;
    case PaneCommandAction::RIGHT:
      return PaneFocusDirection::RIGHT;
    default:
      return std::nullopt;
  }
}

}  // namespace

ParentCommandDispatcher::ParentCommandDispatcher(TrayManager& manager,
                                                 ParentCommandDispatcherConfig dispatcher_config)
    : trays(manager), config(std::move(dispatcher_config)) {}

bool ParentCommandDispatcher::command_mode() const noexcept { return command_mode_enabled; }

bool ParentCommandDispatcher::pane_close_pending() const {
  if (!pending_pane_close.has_value() || trays.active_pane_layout().leaf_nodes().size() != 1U) {
    return false;
  }
  TraySnapshot const active = trays.active_snapshot();
  return active.id == pending_pane_close->id && active.child_pid == pending_pane_close->child_pid;
}

ParentCommandDispatchEffects ParentCommandDispatcher::dispatch(ParentInputCommand const& command,
                                                               base::TerminalSize const size) {
  if (std::holds_alternative<EscapeCommand>(command)) {
    if (pane_close_pending()) {
      pending_pane_close.reset();
      return {.publish_status = true};
    }
    WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
    if (overlay != nullptr) {
      if (overlay->is_running()) {
        return {};
      }
      if (overlay->has_tray_action_confirmation()) {
        overlay->cancel_tray_action_confirmation();
      } else {
        trays.clear_active_worktree_management_overlay();
      }
      command_mode_enabled = false;
      return {.publish_status = true, .redraw = true};
    }
    if (trays.active_pane_move_session().has_value()) {
      static_cast<void>(trays.toggle_active_pane_move());
      return {.publish_status = true, .redraw = true};
    }
    if (trays.active_pane_selection().has_value()) {
      static_cast<void>(trays.toggle_active_pane_selection());
      return {.publish_status = true, .redraw = true};
    }
    if (std::exchange(command_mode_enabled, false)) {
      return {.publish_status = true};
    }
    trays.write_input("\x1b");
    return {};
  }
  if (std::holds_alternative<ToggleCommandModeCommand>(command)) {
    WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
    bool const canceled_action = overlay != nullptr && overlay->has_tray_action_confirmation();
    if (canceled_action) {
      overlay->cancel_tray_action_confirmation();
    }
    command_mode_enabled = !command_mode_enabled;
    return {.publish_status = true, .redraw = canceled_action};
  }
  if (SwitchAnonymousTrayCommand const* const switch_tray =
          std::get_if<SwitchAnonymousTrayCommand>(&command);
      switch_tray != nullptr) {
    pending_pane_close.reset();
    static_cast<void>(trays.switch_to(switch_tray->tray_number));
    return {.publish_status = true, .redraw = true};
  }
  if (std::holds_alternative<SwitchPreviousTrayCommand>(command)) {
    bool const switched = trays.switch_to_previous();
    if (switched) {
      pending_pane_close.reset();
    }
    return {.publish_status = switched, .redraw = switched};
  }
  if (std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
    pending_pane_close.reset();
    bool const closed = toggle_worktree_management_overlay(size);
    if (!closed) {
      command_mode_enabled = false;
    }
    return {.publish_status = true, .redraw = true};
  }
  if (NavigateOverlayCommand const* const navigate = std::get_if<NavigateOverlayCommand>(&command);
      navigate != nullptr) {
    WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
    if (overlay != nullptr) {
      if (overlay->has_tray_action_confirmation()) {
        if (navigate->navigation == OverlayNavigation::ENTER) {
          static_cast<void>(overlay->resolve_tray_action_confirmation(false));
          return {.publish_status = true, .redraw = true};
        }
        return {};
      }
      if (navigate->navigation == OverlayNavigation::TAB ||
          navigate->navigation == OverlayNavigation::BACKTAB) {
        auto const direction = navigate->navigation == OverlayNavigation::TAB
                                   ? WorktreeOverlayModeDirection::NEXT
                                   : WorktreeOverlayModeDirection::PREVIOUS;
        static_cast<void>(overlay->cycle_mode(direction));
        return {};
      }
      overlay->write_input(overlay_navigation_sequence(navigate->navigation));
    }
    return {};
  }
  if (BeginTrayActionCommand const* const begin_action =
          std::get_if<BeginTrayActionCommand>(&command);
      begin_action != nullptr) {
    WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
    if (overlay == nullptr || overlay->has_tray_action_confirmation()) {
      return {};
    }
    TrayActionKind const kind = begin_action->action == TrayActionIntent::CLEAR
                                    ? TrayActionKind::CLEAR
                                    : TrayActionKind::REMOVE;
    std::optional<TrayId> const highlighted = overlay->highlighted_tray_id();
    if (kind == TrayActionKind::REMOVE && highlighted.has_value() &&
        highlighted->kind() == TrayIdKind::WORKTREE &&
        highlighted->worktree_root() == config.protected_worktree_path) {
      overlay->set_picker_action_error("Remove blocked: this worktree runs my-opiniated-editor");
      return {.publish_status = true, .redraw = true};
    }
    bool const started = overlay->begin_tray_action_confirmation(kind);
    return {.publish_status = started, .redraw = started};
  }
  if (ResolveTrayActionCommand const* const resolve_action =
          std::get_if<ResolveTrayActionCommand>(&command);
      resolve_action != nullptr) {
    WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
    if (overlay == nullptr || !overlay->has_tray_action_confirmation()) {
      return {};
    }
    TrayActionResolution resolved =
        resolve_tray_action_confirmation(resolve_action->decision == ConfirmationDecision::CONFIRM);
    return {
        .publish_status = true,
        .redraw = true,
        .trays_destroyed = resolved.trays_destroyed,
        .output_sources_invalidated = resolved.output_sources_invalidated,
        .removed_tray_key = std::move(resolved.removed_tray_key),
    };
  }
  if (PaneCommand const* const pane_command = std::get_if<PaneCommand>(&command);
      pane_command != nullptr) {
    if (trays.active_worktree_management_overlay() != nullptr) {
      return {};
    }
    if (pane_close_pending()) {
      if (pane_command->action != PaneCommandAction::CONFIRM_CLOSE) {
        return {};
      }
      pending_pane_close.reset();
      bool const closed = trays.close_active_focused_pane();
      return {
          .publish_status = true,
          .redraw = closed,
          .trays_destroyed = closed,
          .output_sources_invalidated = closed,
      };
    }
    if (std::optional<PaneFocusDirection> const direction =
            pane_focus_direction(pane_command->action);
        direction.has_value()) {
      return dispatch_pane_direction(*direction);
    }
    bool const closes_tray = pane_command->action == PaneCommandAction::CLOSE &&
                             trays.active_pane_layout().leaf_nodes().size() == 1U;
    if (closes_tray && config.confirm_last_pane_close) {
      pending_pane_close = trays.active_snapshot();
      return {.publish_status = true};
    }
    bool const changed = dispatch_pane_command(pane_command->action);
    bool const closed_pane = pane_command->action == PaneCommandAction::CLOSE && changed;
    return {
        .publish_status = changed,
        .redraw = changed,
        .trays_destroyed = closes_tray && changed,
        .output_sources_invalidated = closed_pane,
    };
  }
  return {};
}

bool ParentCommandDispatcher::dispatch_pane_command(PaneCommandAction const action) {
  switch (action) {
    case PaneCommandAction::UP:
    case PaneCommandAction::DOWN:
    case PaneCommandAction::LEFT:
    case PaneCommandAction::RIGHT:
      return false;
    case PaneCommandAction::SPLIT_LEFT_TO_RIGHT:
      static_cast<void>(
          trays.split_active_focused_pane(PaneSplitAxis::LEFT_TO_RIGHT, PaneInsertion::AFTER));
      return true;
    case PaneCommandAction::SPLIT_ABOVE_BELOW:
      static_cast<void>(
          trays.split_active_focused_pane(PaneSplitAxis::TOP_TO_BOTTOM, PaneInsertion::AFTER));
      return true;
    case PaneCommandAction::TOGGLE_SELECTION_OR_SWAP:
      if (trays.active_pane_move_session().has_value()) {
        return trays.toggle_active_pane_move_swap();
      }
      return trays.toggle_active_pane_selection();
    case PaneCommandAction::PROMOTE:
      if (trays.active_pane_move_session().has_value()) {
        return trays.promote_active_pane_move_target();
      }
      return trays.promote_active_pane_selection();
    case PaneCommandAction::DESCEND:
      if (trays.active_pane_move_session().has_value()) {
        return trays.descend_active_pane_move_target();
      }
      return trays.descend_active_pane_selection();
    case PaneCommandAction::GROW:
      return trays.resize_active_pane_selection(5);
    case PaneCommandAction::SHRINK:
      return trays.resize_active_pane_selection(-5);
    case PaneCommandAction::EQUALIZE:
      return trays.equalize_active_pane_selection();
    case PaneCommandAction::TOGGLE_MOVE:
      return trays.toggle_active_pane_move();
    case PaneCommandAction::CONFIRM_MOVE:
      return trays.advance_active_pane_move();
    case PaneCommandAction::ROTATE:
      return trays.rotate_active_pane_level();
    case PaneCommandAction::TOGGLE_MAXIMIZE:
      return trays.toggle_active_focused_pane_maximized();
    case PaneCommandAction::CLOSE:
      return trays.close_active_focused_pane();
    case PaneCommandAction::CONFIRM_CLOSE:
      return false;
  }
  return false;
}

ParentCommandDispatchEffects ParentCommandDispatcher::dispatch_pane_direction(
    PaneFocusDirection const direction) {
  if (trays.active_pane_move_session().has_value() || trays.active_pane_selection().has_value()) {
    bool const changed = dispatch_pane_edit_direction(direction);
    return {.publish_status = changed, .redraw = changed};
  }

  bool const changed = trays.focus_active_pane_direction(direction);
  if (changed) {
    command_mode_enabled = false;
  }
  return {.publish_status = changed, .redraw = changed};
}

bool ParentCommandDispatcher::dispatch_pane_edit_direction(PaneFocusDirection const direction) {
  std::optional<PaneMoveSession> const& move = trays.active_pane_move_session();
  if (move.has_value()) {
    if (move->stage() == PaneMoveStage::TARGET) {
      return trays.step_active_pane_move_target(direction);
    }
    switch (direction) {
      case PaneFocusDirection::UP:
        return trays.set_active_pane_move_drop_direction(PaneDropDirection::UP);
      case PaneFocusDirection::DOWN:
        return trays.set_active_pane_move_drop_direction(PaneDropDirection::DOWN);
      case PaneFocusDirection::LEFT:
        return trays.set_active_pane_move_drop_direction(PaneDropDirection::LEFT);
      case PaneFocusDirection::RIGHT:
        return trays.set_active_pane_move_drop_direction(PaneDropDirection::RIGHT);
    }
  }
  return trays.step_active_pane_selection(direction);
}

bool ParentCommandDispatcher::toggle_worktree_management_overlay(base::TerminalSize const size) {
  WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
  if (overlay != nullptr) {
    if (!overlay->is_running()) {
      trays.clear_active_worktree_management_overlay();
    }
    return true;
  }

  TraySnapshot const active_tray = trays.active_snapshot();
  trays.set_active_worktree_management_overlay(WorktreeManagementOverlay::start(
      config.parent_executable, config.worktree_registry_path, active_tray.working_directory,
      config.git_executable, config.fzf_executable, active_tray.id, trays.tray_snapshots(), size));
  return false;
}

ParentCommandDispatcher::TrayActionResolution
ParentCommandDispatcher::resolve_tray_action_confirmation(bool const confirmed) {
  WorktreeManagementOverlay* overlay = trays.active_worktree_management_overlay();
  if (overlay == nullptr || !overlay->has_tray_action_confirmation()) {
    return {};
  }
  std::optional<TrayActionRequest> const request =
      overlay->resolve_tray_action_confirmation(confirmed);
  if (!request.has_value()) {
    return {};
  }

  bool const target_is_active = request->tray_id == trays.active_id();
  std::optional<std::string> post_purge_error;
  if (request->kind == TrayActionKind::REMOVE && request->tray_id.kind() == TrayIdKind::WORKTREE) {
    try {
      WorktreeRemover(config.git_executable)
          .remove(WorktreeRemovalRequest{
              .registry_path = config.worktree_registry_path,
              .worktree_path = request->tray_id.worktree_root(),
              .protected_worktree_path = config.protected_worktree_path,
          });
    } catch (std::exception const& error) {
      std::error_code exists_error;
      bool const still_exists =
          std::filesystem::exists(request->tray_id.worktree_root(), exists_error);
      if (still_exists || exists_error != std::error_code{}) {
        overlay->set_picker_action_error("Remove failed: " + std::string(error.what()));
        return {};
      }
      post_purge_error = "Remove failed: " + std::string(error.what());
    }
  }

  bool const destroyed = trays.destroy_tray(request->tray_id);
  if (!destroyed && request->kind == TrayActionKind::CLEAR) {
    overlay->set_picker_action_error("Tray has no in-session content");
    return {};
  }
  bool refreshed_overlay = false;
  if (!target_is_active) {
    overlay = trays.active_worktree_management_overlay();
    if (overlay != nullptr) {
      overlay->refresh_worktree_picker();
      refreshed_overlay = true;
      if (post_purge_error.has_value()) {
        overlay->set_picker_action_error(*post_purge_error);
      }
    }
  }
  return {
      .trays_destroyed = destroyed,
      .output_sources_invalidated = destroyed || refreshed_overlay,
      .removed_tray_key = (destroyed || request->kind == TrayActionKind::REMOVE)
                              ? std::optional<std::string>(request->tray_id.key())
                              : std::nullopt,
  };
}

}  // namespace moe::parent
