#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#include "src/base/file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_session_overlay.h"
#include "src/parent/agent/agent_session_picker_model.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/input/command/parent_input_command.h"
#include "src/parent/input/event/parent_input_event.h"
#include "src/parent/input/parent_input_decoder.h"
#include "src/parent/ledger/ledger_overlay.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/parent/workspace_parent_internal.h"

namespace moe::parent {

using base::TerminalSize;

namespace {

bool route_parent_input_to_active_tray(TrayManager& trays, std::string_view const bytes,
                                       ParentInputDecoder& input_decoder,
                                       ParentCommandDispatcher& command_dispatcher,
                                       AgentContext& agent, WorkspaceServices& services,
                                       TerminalSize const size,
                                       std::optional<base::FileDescriptor> const status_descriptor,
                                       bool const browser_pane_view) {
  bool sources_invalidated = false;
  bool status_published = false;
  if (browser_pane_view) {
    if (!command_dispatcher.command_mode()) {
      write_active_surface_input(trays, agent, services, bytes);
    }
  } else {
    for (ParentInputEvent const& event : input_decoder.consume(bytes)) {
      if (LiteralInputEvent const* const literal = std::get_if<LiteralInputEvent>(&event);
          literal != nullptr) {
        if (!command_dispatcher.command_mode()) {
          write_active_surface_input(trays, agent, services, literal->bytes);
        }
        continue;
      }

      ParentInputCommand const& command = std::get<CommandInputEvent>(event).command;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, services, command, size,
                                  status_descriptor, browser_pane_view, status_published) ||
          sources_invalidated;
    }
  }

  redraw_overlay_if_active(trays, command_dispatcher, agent, services, status_descriptor,
                           browser_pane_view, status_published);
  return sources_invalidated;
}

}  // namespace

bool dispatch_parent_command(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                             AgentContext& agent, WorkspaceServices& services,
                             ParentInputCommand const& command, TerminalSize const size,
                             std::optional<base::FileDescriptor> const status_descriptor,
                             bool const browser_pane_view, bool& status_published) {
  if (services.search_editor_overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      services.search_editor_overlay->write_input("\x1b");
    }
    return false;
  }
  if (services.search_history_overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      services.search_history_overlay.reset();
      services.search_history_overlay_queries.clear();
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
      return true;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          services.search_history_overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          services.search_history_overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          services.search_history_overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          services.search_history_overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          services.search_history_overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    return false;
  }
  ClipboardContext& clipboard = services.clipboard;
  if (clipboard.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      clipboard.overlay.reset();
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
      return true;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          clipboard.overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          clipboard.overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          clipboard.overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          clipboard.overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          clipboard.overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    if (std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
      clipboard.overlay.reset();
    } else {
      return false;
    }
  }
  if (services.ledger.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      services.ledger.overlay.reset();
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
      return true;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      if (nav->navigation == OverlayNavigation::TAB) {
        LedgerPickerView const next_view =
            services.ledger.overlay->view() == LedgerPickerView::ACTIVE ? LedgerPickerView::ALL
                                                                        : LedgerPickerView::ACTIVE;
        static_cast<void>(services.ledger.manager.reload_if_changed());
        services.ledger.overlay->reload(
            next_view,
            build_ledger_picker_rows(services.ledger.manager, next_view,
                                     services.worktree_display.repository_nicknames()),
            std::nullopt, ledger_preview_command(services));
        publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
        status_published = true;
        redraw_active_surface(trays, agent, services, browser_pane_view);
        return true;
      }
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          services.ledger.overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          services.ledger.overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          services.ledger.overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          services.ledger.overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          services.ledger.overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    if (std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
      services.ledger.overlay.reset();
    } else {
      return false;
    }
  }
  if (agent.overlay != nullptr) {
    if (std::holds_alternative<EscapeCommand>(command)) {
      bool closed_overlay = false;
      if (agent.runtime.pending_archive_confirmation().has_value() ||
          services.discussion.manager.pending_archive_confirmation().has_value()) {
        agent.runtime.cancel_archive_confirmation();
        services.discussion.manager.cancel_archive_confirmation();
      } else {
        agent.overlay.reset();
        agent.pending_existing_session_quote.reset();
        closed_overlay = true;
      }
      publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      status_published = true;
      redraw_active_surface(trays, agent, services, browser_pane_view);
      return closed_overlay;
    }
    if (auto const* const nav = std::get_if<NavigateOverlayCommand>(&command); nav != nullptr) {
      if (nav->navigation == OverlayNavigation::TAB) {
        agent.runtime.cancel_archive_confirmation();
        services.discussion.manager.cancel_archive_confirmation();
        AgentPickerView const next_view = agent.overlay->view() == AgentPickerView::RECENT
                                              ? AgentPickerView::ARCHIVE
                                              : AgentPickerView::RECENT;
        std::vector<AgentSessionPickerRow> rows =
            agent.pending_existing_session_quote.has_value()
                ? build_agent_picker_rows(agent.runtime, next_view, current_agent_timestamp())
                : services.discussion.queue.build_unified_picker_rows(
                      agent.runtime, services.discussion.manager, next_view,
                      current_agent_timestamp().milliseconds_since_epoch());
        agent.overlay->reload(next_view, std::move(rows));
        publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
        status_published = true;
        redraw_active_surface(trays, agent, services, browser_pane_view);
        return true;
      }
      switch (nav->navigation) {
        case OverlayNavigation::UP:
          agent.overlay->write_input("\x1b[A");
          break;
        case OverlayNavigation::DOWN:
          agent.overlay->write_input("\x1b[B");
          break;
        case OverlayNavigation::RIGHT:
          agent.overlay->write_input("\x1b[C");
          break;
        case OverlayNavigation::LEFT:
          agent.overlay->write_input("\x1b[D");
          break;
        case OverlayNavigation::ENTER:
          agent.overlay->write_input("\r");
          break;
        case OverlayNavigation::TAB:
        case OverlayNavigation::BACKTAB:
          break;
      }
      return false;
    }
    if (std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
      agent.runtime.cancel_archive_confirmation();
      agent.overlay.reset();
    } else {
      return false;
    }
  } else if (std::holds_alternative<EscapeCommand>(command) &&
             (agent.runtime.pending_archive_confirmation().has_value() ||
              services.discussion.manager.pending_archive_confirmation().has_value())) {
    agent.runtime.cancel_archive_confirmation();
    services.discussion.manager.cancel_archive_confirmation();
    publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    status_published = true;
    return false;
  }

  bool closed_open_discussion_on_nav = false;
  if (std::holds_alternative<SwitchAnonymousTrayCommand>(command) ||
      std::holds_alternative<SwitchPreviousTrayCommand>(command) ||
      std::holds_alternative<ToggleWorktreeOverlayCommand>(command)) {
    agent.runtime.cancel_archive_confirmation();
    agent.pending_tray_launch.reset();
    ++services.user_navigation_epoch;
    if (services.discussion.manager.open_discussion_id().has_value()) {
      services.discussion.manager.set_open_discussion(std::nullopt);
      closed_open_discussion_on_nav = true;
    }
  }
  if (std::holds_alternative<EscapeCommand>(command) &&
      trays.active_worktree_management_overlay() != nullptr) {
    agent.pending_tray_launch.reset();
  }

  std::string const before_tray_key = trays.active_id().key();
  PaneId const before_focused_pane = trays.active_focused_pane_id();
  ParentCommandDispatchEffects const effects = command_dispatcher.dispatch(command, size);
  if (effects.removed_tray_key.has_value()) {
    refresh_known_worktrees_if_changed(services);
  }
  bool const reconciled = reconcile_closed_or_missing_panes(
      trays, agent, services,
      effects.removed_tray_key.has_value()
          ? std::optional<std::string_view>(*effects.removed_tray_key)
          : std::nullopt);
  std::string const after_tray_key = trays.active_id().key();
  PaneId const after_focused_pane = trays.active_focused_pane_id();
  if (after_tray_key != before_tray_key || after_focused_pane != before_focused_pane) {
    ++services.user_navigation_epoch;
    if (services.discussion.manager.open_discussion_id().has_value()) {
      services.discussion.manager.set_open_discussion(std::nullopt);
      closed_open_discussion_on_nav = true;
    }
  }
  bool const focused_onto_pane =
      (after_tray_key != before_tray_key || after_focused_pane != before_focused_pane) &&
      agent.overlay == nullptr && clipboard.overlay == nullptr &&
      services.ledger.overlay == nullptr && trays.active_worktree_management_overlay() == nullptr;
  bool const acknowledged =
      focused_onto_pane && agent.runtime.acknowledge_focused_pane(
                               after_tray_key, after_focused_pane, current_agent_timestamp());
  if (effects.publish_status || reconciled || acknowledged || closed_open_discussion_on_nav) {
    publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
    status_published = true;
  }
  if (effects.redraw) {
    redraw_active_surface(trays, agent, services, browser_pane_view);
  }
  return effects.trays_destroyed || effects.output_sources_invalidated;
}

bool forward_parent_input_to_active_tray(
    TrayManager& trays, ParentInputDecoder& input_decoder,
    ParentCommandDispatcher& command_dispatcher, AgentContext& agent, WorkspaceServices& services,
    TerminalSize const size, std::optional<base::FileDescriptor> const status_descriptor,
    bool const browser_pane_view) {
  std::array<char, 4096> buffer{};
  ssize_t const read_count = ::read(PARENT_INPUT_DESCRIPTOR.value(), buffer.data(), buffer.size());
  if (read_count <= 0) {
    if (read_count == 0 || errno == EINTR || errno == EIO) {
      return false;
    }
    throw std::runtime_error(std::string("read parent input failed: ") + std::strerror(errno));
  }

  return route_parent_input_to_active_tray(
      trays, std::string_view(buffer.data(), static_cast<std::size_t>(read_count)), input_decoder,
      command_dispatcher, agent, services, size, status_descriptor, browser_pane_view);
}

bool read_pane_view_input(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                          AgentContext& agent, WorkspaceServices& services,
                          base::FileDescriptor const view_descriptor, std::string& view_buffer,
                          TerminalSize const size,
                          std::optional<base::FileDescriptor> const status_descriptor) {
  ClipboardContext& clipboard = services.clipboard;
  std::array<char, 4096> buffer{};
  ssize_t const read_count = ::read(view_descriptor.value(), buffer.data(), buffer.size());
  if (read_count <= 0) {
    return false;
  }
  view_buffer.append(buffer.data(), static_cast<std::size_t>(read_count));
  bool sources_invalidated = false;
  while (true) {
    std::optional<PaneViewMessage> const message = decode_pane_view_frame(view_buffer);
    if (!message.has_value()) {
      return sources_invalidated;
    }
    if (auto const* const resize = std::get_if<PaneViewResize>(&*message); resize != nullptr) {
      std::optional<TerminalSize> const previous_size =
          trays.pane_size(resize->tray_key, resize->pane_id);
      bool const found =
          trays.resize_pane_viewport(resize->tray_key, resize->pane_id, resize->size);
      if (found && previous_size.has_value()) {
        if (same_size(*previous_size, resize->size)) {
          send_pane_snapshot(trays, view_descriptor, resize->tray_key, resize->pane_id);
        } else {
          send_pane_resized_event(view_descriptor, resize->tray_key, resize->pane_id, resize->size);
        }
      }
    } else if (auto const* const input = std::get_if<PaneViewInput>(&*message); input != nullptr) {
      bool const had_foreground =
          trays.pane_has_foreground_process(input->tray_key, input->pane_id);
      if (trays.write_pane_input(input->tray_key, input->pane_id, input->bytes) && had_foreground) {
        agent.runtime.record_pane_activity(input->tray_key, input->pane_id,
                                           current_agent_timestamp());
      }
    } else if (auto const* const sync = std::get_if<PaneViewSyncRequest>(&*message);
               sync != nullptr) {
      if (sync->tray_key.has_value() && sync->pane_id.has_value()) {
        send_pane_snapshot(trays, view_descriptor, *sync->tray_key, *sync->pane_id);
        if (std::optional<TerminalSize> const pane_size =
                trays.pane_size(*sync->tray_key, *sync->pane_id);
            pane_size.has_value()) {
          send_pane_resized_event(view_descriptor, *sync->tray_key, *sync->pane_id, *pane_size);
        }
      } else {
        for (TrayPaneOutputSource const& source : trays.output_sources()) {
          send_pane_snapshot(trays, view_descriptor, source.tray_id.key(), source.pane_id);
          if (std::optional<TerminalSize> const pane_size =
                  trays.pane_size(source.tray_id.key(), source.pane_id);
              pane_size.has_value()) {
            send_pane_resized_event(view_descriptor, source.tray_id.key(), source.pane_id,
                                    *pane_size);
          }
        }
        send_host_resources_event(view_descriptor, services.host_resources.latest());
        static_cast<void>(services.ledger.manager.reload_if_changed());
        send_ledger_snapshot_event(view_descriptor, services.ledger.manager);
        if (std::optional<DiscussionId> const open_disc =
                services.discussion.manager.open_discussion_id();
            open_disc.has_value()) {
          if (Discussion const* const detail = services.discussion.manager.find(*open_disc);
              detail != nullptr) {
            send_discussion_detail_event(view_descriptor, *detail, services.discussion.queue,
                                         agent.runtime);
          }
        }
        if (services.search_editor_overlay != nullptr ||
            services.search_history_overlay != nullptr || agent.overlay != nullptr ||
            clipboard.overlay != nullptr || services.ledger.overlay != nullptr ||
            trays.active_worktree_management_overlay() != nullptr) {
          redraw_active_surface(trays, agent, services, true);
        }
      }
    } else if (auto const* const command = std::get_if<PaneViewCommand>(&*message);
               command != nullptr) {
      bool status_published = false;
      sources_invalidated =
          dispatch_parent_command(trays, command_dispatcher, agent, services, command->command,
                                  size, status_descriptor, true, status_published) ||
          sources_invalidated;
      redraw_overlay_if_active(trays, command_dispatcher, agent, services, status_descriptor, true,
                               status_published);
    } else if (auto const* const agent_action = std::get_if<PaneViewAgentAction>(&*message);
               agent_action != nullptr) {
      sources_invalidated =
          handle_agent_browser_action(
              trays, command_dispatcher, agent, services, agent_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const clip_action = std::get_if<PaneViewClipboardAction>(&*message);
               clip_action != nullptr) {
      sources_invalidated =
          handle_clipboard_browser_action(
              trays, command_dispatcher, agent, services, clip_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const search_action = std::get_if<PaneViewFileSearchAction>(&*message);
               search_action != nullptr) {
      sources_invalidated =
          handle_file_search_browser_action(
              trays, command_dispatcher, agent, services, search_action->payload,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const ledger_action = std::get_if<PaneViewLedgerAction>(&*message);
               ledger_action != nullptr) {
      sources_invalidated =
          handle_ledger_browser_action(
              trays, command_dispatcher, agent, services, ledger_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const discussion_action =
                   std::get_if<PaneViewDiscussionAction>(&*message);
               discussion_action != nullptr) {
      sources_invalidated =
          handle_discussion_browser_action(
              trays, command_dispatcher, agent, services, discussion_action->payload, size,
              ParentChannels{.status = status_descriptor, .view = view_descriptor}) ||
          sources_invalidated;
    } else if (auto const* const focus = std::get_if<PaneViewFocus>(&*message); focus != nullptr) {
      if (services.search_editor_overlay == nullptr && services.search_history_overlay == nullptr &&
          agent.overlay == nullptr && clipboard.overlay == nullptr &&
          services.ledger.overlay == nullptr &&
          trays.active_worktree_management_overlay() == nullptr &&
          !command_dispatcher.pane_close_pending() && !trays.active_pane_selection().has_value() &&
          !trays.active_pane_move_session().has_value() &&
          !agent.runtime.pending_archive_confirmation().has_value() &&
          focus->tray_key == trays.active_id().key() &&
          focus->pane_id != trays.active_focused_pane_id() &&
          trays.focus_active_pane(focus->pane_id)) {
        static_cast<void>(agent.runtime.acknowledge_focused_pane(focus->tray_key, focus->pane_id,
                                                                 current_agent_timestamp()));
        publish_parent_status(trays, command_dispatcher, agent, services, status_descriptor);
      }
    }
  }
}

}  // namespace moe::parent
