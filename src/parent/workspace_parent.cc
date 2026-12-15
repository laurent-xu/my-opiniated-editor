#include "src/parent/workspace_parent.h"

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_provider_event_channel.h"
#include "src/parent/agent/agent_provider_event_forwarder.h"
#include "src/parent/agent/agent_repo_permissions.h"
#include "src/parent/agent/agent_resume_command.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_overlay.h"
#include "src/parent/agent/agent_session_registry_store.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/clipboard/clipboard_manager.h"
#include "src/parent/clipboard/clipboard_overlay.h"
#include "src/parent/clipboard/clipboard_store.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/input/parent_input_decoder.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/ipc/workspace_ipc_client.h"
#include "src/parent/ledger/ledger_manager.h"
#include "src/parent/ledger/ledger_overlay.h"
#include "src/parent/ledger/ledger_store.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/runtime/parent_command_dispatcher_config.h"
#include "src/parent/runtime/raw_terminal_mode_guard.h"
#include "src/parent/search/selection_search_history.h"
#include "src/parent/shell/shell_configuration.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/registration/worktree_repository_registrar.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/parent/worktree/worktree_helper_commands.h"

namespace moe::parent {

using base::TerminalSize;

namespace {

constexpr int POLL_TIMEOUT_MILLISECONDS = 50;
constexpr std::int64_t MAINTENANCE_INTERVAL_MS = 60000;
constexpr std::chrono::milliseconds AGENT_PROCESS_POLL_INTERVAL{500};
constexpr std::chrono::milliseconds CLIPBOARD_SYNC_POLL_INTERVAL{1500};
constexpr std::chrono::milliseconds HOST_RESOURCES_INITIAL_POLL_INTERVAL{500};
constexpr std::chrono::milliseconds HOST_RESOURCES_POLL_INTERVAL{2000};
constexpr char const* PARENT_STATUS_DESCRIPTOR_ENVIRONMENT = "MOE_PARENT_STATUS_FD";
constexpr char const* PARENT_VIEW_DESCRIPTOR_ENVIRONMENT = "MOE_PARENT_VIEW_FD";

std::sig_atomic_t volatile stop_requested = 0;

void handle_stop_signal(int const signal_number) {
  static_cast<void>(signal_number);
  stop_requested = 1;
}

}  // namespace

bool is_parent_shutdown_requested() noexcept { return stop_requested != 0; }

std::optional<ProcStatIdentity> read_proc_stat_identity(base::ProcessId const pid) noexcept {
  if (pid.value() <= 0) {
    return std::nullopt;
  }
  std::array<char, 64> path_buf{};
  int const path_len = std::snprintf(path_buf.data(), path_buf.size(), "/proc/%d/stat",
                                     static_cast<int>(pid.value()));
  if (path_len <= 0 || static_cast<std::size_t>(path_len) >= path_buf.size()) {
    return std::nullopt;
  }
  int const fd = ::open(path_buf.data(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return std::nullopt;
  }
  std::array<char, 1024> buf{};
  ssize_t const n = ::read(fd, buf.data(), buf.size());
  ::close(fd);
  if (n <= 0) {
    return std::nullopt;
  }
  std::string_view const content(buf.data(), static_cast<std::size_t>(n));
  std::size_t const rparen = content.rfind(')');
  if (rparen == std::string_view::npos || rparen + 2U >= content.size()) {
    return std::nullopt;
  }
  std::string_view rest = content.substr(rparen + 2U);
  // Fields after ") ": 0=state, 1=ppid, 2=pgrp, ..., 19=starttime.
  char state = '\0';
  pid_t ppid = 0;
  pid_t pgrp = 0;
  std::uint64_t starttime = 0U;
  std::size_t field_index = 0U;
  std::size_t pos = 0U;
  while (pos < rest.size() && field_index <= 19U) {
    while (pos < rest.size() && (rest[pos] == ' ' || rest[pos] == '\n' || rest[pos] == '\r')) {
      ++pos;
    }
    if (pos >= rest.size()) {
      break;
    }
    std::size_t end = pos;
    while (end < rest.size() && rest[end] != ' ' && rest[end] != '\n' && rest[end] != '\r') {
      ++end;
    }
    std::string_view const tok = rest.substr(pos, end - pos);
    if (field_index == 0U) {
      if (tok.empty()) {
        return std::nullopt;
      }
      state = tok[0];
    } else if (field_index == 1U) {
      auto const [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), ppid);
      if (ec != std::errc{} || ptr != tok.data() + tok.size()) {
        return std::nullopt;
      }
    } else if (field_index == 2U) {
      auto const [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), pgrp);
      if (ec != std::errc{} || ptr != tok.data() + tok.size()) {
        return std::nullopt;
      }
    } else if (field_index == 19U) {
      auto const [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), starttime);
      if (ec != std::errc{} || ptr != tok.data() + tok.size()) {
        return std::nullopt;
      }
      return ProcStatIdentity{
          .state = state,
          .ppid = base::ProcessId(ppid),
          .pgrp = base::ProcessId(pgrp),
          .starttime = starttime,
      };
    }
    ++field_index;
    pos = end;
  }
  return std::nullopt;
}

namespace {

std::optional<base::FileDescriptor> inherited_descriptor_from_environment(
    char const* const environment) {
  char const* const value = std::getenv(environment);
  if (!has_value(value)) {
    return std::nullopt;
  }

  int descriptor_value = -1;
  char const* const end = value + std::strlen(value);
  std::from_chars_result const result = std::from_chars(value, end, descriptor_value);
  if (result.ec != std::errc{} || result.ptr != end || descriptor_value < 0) {
    throw std::runtime_error(std::string("invalid ") + environment);
  }
  int const descriptor_flags = fcntl(descriptor_value, F_GETFD);
  if (descriptor_flags < 0 ||
      fcntl(descriptor_value, F_SETFD, descriptor_flags | FD_CLOEXEC) != 0) {
    throw std::runtime_error(std::string("failed to protect ") + environment + ": " +
                             std::strerror(errno));
  }
  if (unsetenv(environment) != 0) {
    throw std::runtime_error(std::string("failed to clear ") + environment + ": " +
                             std::strerror(errno));
  }
  return base::FileDescriptor(descriptor_value);
}

bool configure_terminal_environment() {
  std::string const terminal_type(terminal_type_for_child(std::getenv("TERM")));
  if (setenv("TERM", terminal_type.c_str(), 1) != 0) {
    std::cerr << "workspace_parent: failed to set TERM: " << std::strerror(errno) << '\n';
    return false;
  }
  return true;
}

void finish_search_editor_overlay(TrayManager const& trays,
                                  ParentCommandDispatcher const& command_dispatcher,
                                  AgentContext const& agent, WorkspaceServices& services,
                                  ParentChannels const channels, bool const browser_pane_view) {
  std::optional<std::string> const edited = services.search_editor_overlay->edited_text();
  std::optional<int> const exit_code = services.search_editor_overlay->exit_code();
  std::string const editor_exe = services.search_editor_overlay->executable();
  services.search_editor_overlay.reset();
  if (!edited.has_value() && exit_code.has_value() && (*exit_code == 126 || *exit_code == 127)) {
    services.clipboard.manager.set_notice("Search editor failed to start (exit " +
                                          std::to_string(*exit_code) + "): " + editor_exe);
  }
  write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
  send_selection_search_edit_result_event(channels.view, edited);
  publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
  redraw_active_surface(trays, agent, services, browser_pane_view);
}

void process_workspace_ipc_events(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  TerminalSize const size, ParentChannels const channels,
                                  bool const browser_pane_view, bool const ipc_ready,
                                  bool const ipc_writable) {
  if (services.ipc == nullptr) {
    return;
  }
  if (ipc_writable && !ipc_ready) {
    services.ipc->flush_writable();
  }
  if (!ipc_ready) {
    return;
  }

  ClipboardContext& clipboard = services.clipboard;
  bool clipboard_updated = false;
  bool agent_registered = false;
  bool ledger_updated = false;
  bool spawn_updated = false;
  bool repository_updated = false;
  bool review_updated = false;
  bool ipc_error_reported = false;
  // R11-H2: Never allow a storage/IPC callback exception to unwind out of the parent event loop.
  try {
    services.ipc->process_readable(WorkspaceIpcCallbacks{
        .on_clipboard_copy =
            [&](std::string_view const text, std::string_view const source_str,
                std::optional<EditorPaneIdentity> const& sender) {
              ClipboardPushResult const pushed = clipboard.manager.push(
                  text, parse_clipboard_source(source_str), current_clipboard_timestamp_ms());
              if (pushed.accepted && pushed.entry.has_value()) {
                clipboard.manager.set_notice(
                    "Copied " + format_clipboard_byte_size(pushed.entry->metadata.byte_size));
                broadcast_clipboard_change(
                    services, channels.view, *pushed.entry,
                    {.source_label = "editor", .sync_browser = true, .exclude_editor = sender});
                clipboard_updated = true;
                return true;
              }
              return false;
            },
        .on_clipboard_paste = [&]() -> std::optional<std::string> {
          clipboard.manager.reload_if_changed();
          std::optional<ClipboardEntry> const top = clipboard.manager.latest();
          if (!top.has_value()) {
            return std::nullopt;
          }
          return top->text;
        },
        .on_editor_registered =
            [&](EditorPaneIdentity const& editor) {
              clipboard.manager.reload_if_changed();
              if (std::optional<ClipboardEntry> const top = clipboard.manager.latest();
                  top.has_value()) {
                services.ipc->send_clipboard_update(editor, top->text);
              }
            },
        .on_register_cli_agent =
            [&](CliAgentRegistrationRequest const& request) -> std::optional<std::string> {
          std::optional<AgentProvider> const provider =
              parse_agent_provider_wire_name(request.provider);
          if (!provider.has_value()) {
            return std::nullopt;
          }
          std::optional<AgentSessionLocation> const location =
              resolve_pane_location(trays, services, request.tray_key, request.pane_id);
          if (!location.has_value()) {
            return std::nullopt;
          }
          AgentSessionId const session_id =
              agent.runtime.register_cli_launch(*provider, *location, current_agent_timestamp());
          agent_registered = true;
          return session_id.value();
        },
        .on_ledger_list =
            [&](LedgerListIpcRequest const& request) {
              return handle_ledger_list_ipc(services, request);
            },
        .on_ledger_add =
            [&](LedgerAddIpcRequest const& request) {
              IpcJsonResult res = handle_ledger_add_ipc(services, request, channels);
              if (res.ok) {
                ledger_updated = true;
              }
              return res;
            },
        .on_ledger_update =
            [&](LedgerUpdateIpcRequest const& request) {
              IpcJsonResult res = handle_ledger_update_ipc(services, request, channels);
              if (res.ok) {
                ledger_updated = true;
              }
              return res;
            },
        .on_ledger_delete =
            [&](std::string_view const item_id) {
              IpcJsonResult res = handle_ledger_delete_ipc(services, item_id, channels);
              if (res.ok) {
                ledger_updated = true;
              }
              return res;
            },
        .on_list_workspace = [&]() { return handle_list_workspace_ipc(trays, services); },
        .on_spawn_agent =
            [&](SpawnAgentIpcRequest const& request) {
              return handle_spawn_agent_ipc(trays, command_dispatcher, agent, services, request,
                                            size, channels, spawn_updated);
            },
        .on_set_repository_nickname =
            [&](RepositoryNicknameIpcRequest const& request) {
              return handle_set_repository_nickname_ipc(trays, agent, services, request,
                                                        repository_updated);
            },
        .on_review_reply =
            [&](ReviewReplyIpcRequest const& request) {
              return handle_workspace_review_reply_ipc(trays, agent, services, request, channels,
                                                       review_updated);
            },
    });
  } catch (std::exception const& error) {
    std::cerr << "workspace_parent: workspace IPC handler error: " << error.what() << '\n';
    agent.runtime.set_status_notice(std::string("Workspace IPC error: ") + error.what());
    ipc_error_reported = true;
  }
  if (agent_registered || spawn_updated || review_updated) {
    reload_agent_overlay_if_open(agent, services);
  }
  if (clipboard_updated || agent_registered || ledger_updated || spawn_updated ||
      repository_updated || review_updated || ipc_error_reported) {
    if (clipboard_updated && clipboard.overlay != nullptr) {
      ClipboardView const view = clipboard.overlay->view();
      clipboard.overlay->reload(
          view,
          build_clipboard_picker_rows(clipboard.manager, view, current_clipboard_timestamp_ms()),
          std::nullopt, clipboard_preview_command(clipboard));
      redraw_active_surface(trays, agent, services, browser_pane_view);
    } else if ((ledger_updated && services.ledger.overlay != nullptr) ||
               ((agent_registered || spawn_updated || review_updated) &&
                agent.overlay != nullptr) ||
               (repository_updated &&
                (agent.overlay != nullptr || services.ledger.overlay != nullptr ||
                 trays.active_worktree_management_overlay() != nullptr))) {
      redraw_active_surface(trays, agent, services, browser_pane_view);
    }
    publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
  }
}

bool poll_search_editor_overlay(TrayManager const& trays,
                                ParentCommandDispatcher const& command_dispatcher,
                                AgentContext const& agent, WorkspaceServices& services,
                                pollfd const& descriptor,
                                base::FileDescriptor const polled_overlay_fd,
                                ParentChannels const channels, bool const browser_pane_view) {
  if (services.search_editor_overlay == nullptr) {
    return false;
  }
  std::optional<base::FileDescriptor> const current_overlay_fd =
      services.search_editor_overlay->process_file_descriptor();
  if (!current_overlay_fd.has_value() || current_overlay_fd->value() != polled_overlay_fd.value()) {
    return false;
  }
  if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
    static_cast<void>(services.search_editor_overlay->read_process_output());
    if (std::optional<std::string> const output =
            services.search_editor_overlay->take_pending_output();
        output.has_value()) {
      write_all(PARENT_OUTPUT_DESCRIPTOR, *output);
    }
  }
  static_cast<void>(services.search_editor_overlay->refresh_process_state());
  if (services.search_editor_overlay->finished()) {
    finish_search_editor_overlay(trays, command_dispatcher, agent, services, channels,
                                 browser_pane_view);
    return true;
  }
  return false;
}

bool poll_search_history_overlay(TrayManager const& trays,
                                 ParentCommandDispatcher const& command_dispatcher,
                                 AgentContext const& agent, WorkspaceServices& services,
                                 pollfd const& descriptor,
                                 base::FileDescriptor const polled_overlay_fd,
                                 ParentChannels const channels, bool const browser_pane_view) {
  if (services.search_history_overlay == nullptr) {
    return false;
  }
  std::optional<base::FileDescriptor> const current_overlay_fd =
      services.search_history_overlay->process_file_descriptor();
  if (!current_overlay_fd.has_value() || current_overlay_fd->value() != polled_overlay_fd.value()) {
    return false;
  }
  bool changed = false;
  if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
    changed = services.search_history_overlay->read_process_output();
  }
  changed = services.search_history_overlay->refresh_process_state() || changed;
  if (services.search_history_overlay->finished()) {
    std::optional<std::size_t> const selected = services.search_history_overlay->selected_index();
    std::optional<std::string> picked;
    if (selected.has_value() && *selected < services.search_history_overlay_queries.size()) {
      picked = services.search_history_overlay_queries[*selected];
    }
    services.search_history_overlay.reset();
    services.search_history_overlay_queries.clear();
    if (picked.has_value()) {
      if (services.search_history.record(*picked)) {
        send_selection_search_history_event(channels.view, services.search_history.entries());
      }
      send_selection_search_history_picked_event(channels.view, *picked);
    }
    publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return true;
  }
  if (changed) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, services.search_history_overlay->redraw_output());
  }
  return false;
}

bool poll_clipboard_overlay(TrayManager& trays, ParentCommandDispatcher const& command_dispatcher,
                            AgentContext& agent, WorkspaceServices& services,
                            pollfd const& descriptor, base::FileDescriptor const polled_overlay_fd,
                            ParentChannels const channels, bool const browser_pane_view) {
  ClipboardContext& clipboard = services.clipboard;
  if (clipboard.overlay == nullptr) {
    return false;
  }
  std::optional<base::FileDescriptor> const current_overlay_fd =
      clipboard.overlay->process_file_descriptor();
  if (!current_overlay_fd.has_value() || current_overlay_fd->value() != polled_overlay_fd.value()) {
    return false;
  }
  bool changed = false;
  if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
    changed = clipboard.overlay->read_process_output();
  }
  changed = clipboard.overlay->refresh_process_state() || changed;
  if (clipboard.overlay->finished()) {
    std::optional<ClipboardEntryId> const selected = clipboard.overlay->selected_entry_id();
    clipboard.overlay.reset();
    if (selected.has_value()) {
      if (std::optional<ClipboardEntry> const promoted =
              clipboard.manager.promote(*selected, current_clipboard_timestamp_ms());
          promoted.has_value()) {
        broadcast_clipboard_change(services, channels.view, *promoted,
                                   {.source_label = "promote", .sync_browser = true});
        std::string const tray_key = trays.active_id().key();
        PaneId const pane_id = trays.active_focused_pane_id();
        static_cast<void>(enqueue_pane_paste(
            trays, agent, clipboard,
            PanePasteRequest{.tray_key = tray_key, .pane_id = pane_id, .text = promoted->text}));
        if (trays.pane_has_foreground_process(tray_key, pane_id)) {
          agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
        }
      }
    }
    publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return true;
  }
  if (changed) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, clipboard.overlay->redraw_output());
  }
  return false;
}

bool poll_ledger_overlay(TrayManager const& trays,
                         ParentCommandDispatcher const& command_dispatcher,
                         AgentContext const& agent, WorkspaceServices& services,
                         pollfd const& descriptor, base::FileDescriptor const polled_overlay_fd,
                         ParentChannels const channels, bool const browser_pane_view) {
  LedgerContext& ledger = services.ledger;
  if (ledger.overlay == nullptr) {
    return false;
  }
  std::optional<base::FileDescriptor> const current_overlay_fd =
      ledger.overlay->process_file_descriptor();
  if (!current_overlay_fd.has_value() || current_overlay_fd->value() != polled_overlay_fd.value()) {
    return false;
  }
  bool changed = false;
  if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
    changed = ledger.overlay->read_process_output();
  }
  changed = ledger.overlay->refresh_process_state() || changed;
  if (ledger.overlay->finished()) {
    std::optional<LedgerItemId> const selected = ledger.overlay->selected_item_id();
    ledger.overlay.reset();
    if (selected.has_value()) {
      static_cast<void>(ledger.manager.reload_if_changed());
      send_ledger_snapshot_event(channels.view, ledger.manager);
      send_open_ledger_dispatch_event(channels.view, selected->value());
    }
    publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return true;
  }
  if (changed) {
    write_all(PARENT_OUTPUT_DESCRIPTOR, ledger.overlay->redraw_output());
  }
  return false;
}

bool poll_agent_overlay(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                        AgentContext& agent, WorkspaceServices& services, pollfd const& descriptor,
                        base::FileDescriptor const polled_overlay_fd, ParentChannels const channels,
                        bool const browser_pane_view) {
  if (agent.overlay == nullptr) {
    return false;
  }
  std::optional<base::FileDescriptor> const current_overlay_fd =
      agent.overlay->process_file_descriptor();
  if (!current_overlay_fd.has_value() || current_overlay_fd->value() != polled_overlay_fd.value()) {
    return false;
  }
  std::optional<AgentSessionId> const previous_highlighted =
      agent.overlay->highlighted_session_id();
  bool changed = false;
  if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
    changed = agent.overlay->read_process_output();
  }
  changed = agent.overlay->refresh_process_state() || changed;
  if (agent.overlay->finished()) {
    std::optional<AgentSessionId> const selected = agent.overlay->selected_session_id();
    std::optional<std::string> const selected_discussion = agent.overlay->selected_discussion_id();
    std::optional<QuotedPromptContext> pending_quote =
        std::move(agent.pending_existing_session_quote);
    agent.pending_existing_session_quote.reset();
    agent.overlay.reset();
    agent.preview_redraw_dirty = false;
    if (selected.has_value()) {
      bool const had_open_discussion = services.discussion.manager.open_discussion_id().has_value();
      services.discussion.manager.set_open_discussion(std::nullopt);
      AgentSession const* const before = agent.runtime.find(*selected);
      bool const will_resume =
          before != nullptr &&
          (before->state == AgentSessionState::ARCHIVED ||
           before->state == AgentSessionState::CLOSED ||
           (before->state == AgentSessionState::NEEDS_ACTION &&
            before->needs_action_reason == AgentNeedsActionReason::INTERRUPTED) ||
           !trays.has_pane(before->location.tray_key, before->location.pane_id) ||
           (trays.pane_is_prompt_ready(before->location.tray_key, before->location.pane_id) &&
            !trays.pane_has_foreground_process(before->location.tray_key,
                                               before->location.pane_id)));
      static_cast<void>(focus_or_resume_session(*selected, trays, agent, services, channels.view,
                                                had_open_discussion));
      if (pending_quote.has_value()) {
        if (AgentSession const* const target = agent.runtime.find(*selected);
            target != nullptr && target->state != AgentSessionState::ARCHIVED &&
            target->state != AgentSessionState::CLOSED &&
            trays.has_pane(target->location.tray_key, target->location.pane_id)) {
          send_open_existing_session_composer_event(channels.view, *target, *pending_quote,
                                                    will_resume);
        }
      }
    } else if (selected_discussion.has_value() &&
               is_valid_discussion_identifier(*selected_discussion)) {
      static_cast<void>(open_discussion_in_ui(trays, command_dispatcher, agent, services,
                                              DiscussionId(*selected_discussion), channels,
                                              pending_quote));
    }
    publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
    redraw_active_surface(trays, agent, services, browser_pane_view);
    return true;
  }
  if (changed) {
    if (agent.overlay->highlighted_session_id() != previous_highlighted) {
      if (browser_pane_view) {
        publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
        write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
      } else {
        maybe_redraw_agent_picker_preview(trays, agent, /*force=*/true);
      }
    } else {
      write_all(PARENT_OUTPUT_DESCRIPTOR, agent.overlay->redraw_output());
    }
  }
  return false;
}

void poll_worktree_overlays(TrayManager& trays, ParentCommandDispatcher const& command_dispatcher,
                            AgentContext& agent, WorkspaceServices& services,
                            std::vector<TrayOutputSource> const& overlay_sources,
                            std::span<pollfd const> const overlay_descriptors,
                            ParentChannels const channels, bool const browser_pane_view) {
  for (std::size_t index = 0; index < overlay_sources.size(); ++index) {
    WorktreeManagementOverlay* const overlay =
        trays.worktree_management_overlay(overlay_sources[index].tray_id);
    if (overlay == nullptr) {
      continue;
    }
    std::optional<base::FileDescriptor> const current_descriptor =
        overlay->process_file_descriptor();
    if (!current_descriptor.has_value() ||
        current_descriptor->value() != overlay_sources[index].file_descriptor.value()) {
      continue;
    }

    pollfd const& descriptor = overlay_descriptors[index];
    bool changed = false;
    if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      changed = overlay->read_process_output();
    }
    changed = overlay->refresh_process_state() || changed;
    if (overlay->take_registry_mutated()) {
      services.known_worktrees_mtime.reset();
    }
    if (refresh_known_worktrees_if_changed(services)) {
      if (sync_agent_session_tray_labels(agent, services)) {
        reload_agent_overlay_if_open(agent, services);
      }
      reload_ledger_overlay_if_open(services);
    }
    std::optional<TrayId> const tray_to_open = overlay->take_tray_to_open();
    if (tray_to_open.has_value()) {
      TrayId const source_tray = overlay_sources[index].tray_id;
      std::string const before_tray_key = trays.active_id().key();
      PaneId const before_focused_pane = trays.active_focused_pane_id();
      trays.clear_worktree_management_overlay(source_tray);
      try {
        if (tray_to_open->kind() == TrayIdKind::ANONYMOUS) {
          static_cast<void>(trays.switch_to(tray_to_open->anonymous_number()));
        } else {
          static_cast<void>(trays.switch_to_worktree(tray_to_open->worktree_root()));
        }
        services.discussion.manager.set_open_discussion(std::nullopt);
        ++services.user_navigation_epoch;
        std::string const after_tray_key = trays.active_id().key();
        PaneId const after_focused_pane = trays.active_focused_pane_id();
        if (after_tray_key != before_tray_key || after_focused_pane != before_focused_pane) {
          static_cast<void>(agent.runtime.acknowledge_focused_pane(
              after_tray_key, after_focused_pane, current_agent_timestamp()));
        }
        if (agent.pending_tray_launch.has_value()) {
          PendingTrayAgentLaunch const pending = std::move(*agent.pending_tray_launch);
          agent.pending_tray_launch.reset();
          if (pending.quoted.has_value()) {
            send_open_prompt_composer_event(channels.view, pending.provider, trays.active_id(),
                                            services, *pending.quoted);
          } else {
            static_cast<void>(launch_agent_in_active_tray(trays, command_dispatcher, agent,
                                                          services, pending.provider, std::nullopt,
                                                          channels));
          }
        }
        publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
        redraw_active_surface(trays, agent, services, browser_pane_view);
      } catch (std::exception const& error) {
        write_all(PARENT_OUTPUT_DESCRIPTOR,
                  "\r\nWorktree switch failed: " + std::string(error.what()) + "\r\n");
      }
      continue;
    }
    if (changed && overlay_sources[index].tray_id == trays.active_id()) {
      publish_parent_status(trays, command_dispatcher, agent, services, channels.status);
      if (overlay->take_full_redraw_request()) {
        redraw_active_surface(trays, agent, services, browser_pane_view);
      } else if (services.search_editor_overlay == nullptr &&
                 services.search_history_overlay == nullptr && agent.overlay == nullptr &&
                 services.clipboard.overlay == nullptr && services.ledger.overlay == nullptr) {
        write_all(PARENT_OUTPUT_DESCRIPTOR,
                  browser_pane_view ? overlay->redraw_output()
                                    : trays.active_worktree_management_overlay_redraw_output(true));
      }
    }
  }
}

bool write_fd_all(int const fd, std::string_view remaining) noexcept {
  while (!remaining.empty()) {
    ssize_t const written = ::write(fd, remaining.data(), remaining.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    remaining.remove_prefix(static_cast<std::size_t>(written));
  }
  return true;
}

void write_verified_launch_status_atomic(char const* const status_path,
                                         std::string_view const content) noexcept {
  if (status_path == nullptr || status_path[0] == '\0') {
    return;
  }
  std::string const tmp_path = std::string(status_path) + ".tmp";
  int const fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) {
    return;
  }
  bool const ok = write_fd_all(fd, content);
  ::close(fd);
  if (!ok || ::rename(tmp_path.c_str(), status_path) != 0) {
    static_cast<void>(::unlink(tmp_path.c_str()));
  }
}

bool is_env_executable_name(std::string_view const name) noexcept { return name == "env"; }

std::optional<std::string> read_proc_comm(pid_t const pid) {
  std::string const proc_path = "/proc/" + std::to_string(pid) + "/comm";
  int const fd = ::open(proc_path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return std::nullopt;
  }
  std::array<char, 64> buf{};
  ssize_t const n = ::read(fd, buf.data(), buf.size());
  ::close(fd);
  if (n <= 0) {
    return std::nullopt;
  }
  std::string comm(buf.data(), static_cast<std::size_t>(n));
  while (!comm.empty() && (comm.back() == '\n' || comm.back() == '\r')) {
    comm.pop_back();
  }
  return comm;
}

std::string generate_verified_launch_ack_token() {
  std::array<unsigned char, 16> raw{};
  std::size_t filled = 0U;
  while (filled < raw.size()) {
    ssize_t const n = ::getrandom(raw.data() + filled, raw.size() - filled, 0U);
    if (n > 0) {
      filled += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
  if (filled < raw.size()) {
    int const fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      while (filled < raw.size()) {
        ssize_t const n = ::read(fd, raw.data() + filled, raw.size() - filled);
        if (n > 0) {
          filled += static_cast<std::size_t>(n);
          continue;
        }
        if (n < 0 && errno == EINTR) {
          continue;
        }
        break;
      }
      ::close(fd);
    }
  }
  if (filled < raw.size()) {
    auto const now_ns =
        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    auto const pid_val = static_cast<std::uint64_t>(::getpid());
    std::memcpy(raw.data(), &now_ns, sizeof(now_ns));
    std::memcpy(raw.data() + sizeof(now_ns), &pid_val, sizeof(pid_val));
  }
  constexpr std::string_view HEX = "0123456789abcdef";
  std::string token;
  token.reserve(raw.size() * 2U);
  for (unsigned char const byte : raw) {
    token.push_back(HEX[byte >> 4U]);
    token.push_back(HEX[byte & 0x0FU]);
  }
  return token;
}

sig_atomic_t volatile verified_launch_sigchld_write_fd = -1;
sig_atomic_t volatile verified_launch_sigterm_write_fd = -1;

void handle_verified_launch_sigchld(int /*signum*/) noexcept {
  int const saved_errno = errno;
  int const fd = verified_launch_sigchld_write_fd;
  if (fd >= 0) {
    char const marker = '.';
    static_cast<void>(::write(fd, &marker, 1U));
  }
  errno = saved_errno;
}

void handle_verified_launch_sigterm(int /*signum*/) noexcept {
  int const saved_errno = errno;
  int const fd = verified_launch_sigterm_write_fd;
  if (fd >= 0) {
    char const marker = 'T';
    static_cast<void>(::write(fd, &marker, 1U));
  }
  errno = saved_errno;
}

struct DescendantProcessInfo {
  pid_t pid = 0;
  pid_t pgrp = 0;
  char state = '\0';
};

struct DescendantTreeQuery {
  pid_t root_pid = 0;
  pid_t direct_child = 0;
};

std::vector<DescendantProcessInfo> collect_live_descendant_processes(
    DescendantTreeQuery const query) {
  std::unordered_map<pid_t, std::vector<DescendantProcessInfo>> by_ppid;
  DIR* const proc_dir = ::opendir("/proc");
  if (proc_dir != nullptr) {
    while (dirent const* const entry = ::readdir(proc_dir)) {
      std::string_view const name(entry->d_name);
      if (name.empty()) {
        continue;
      }
      pid_t parsed_pid = 0;
      auto const [ptr, ec] = std::from_chars(name.data(), name.data() + name.size(), parsed_pid);
      if (ec != std::errc{} || ptr != name.data() + name.size() || parsed_pid <= 0) {
        continue;
      }
      std::optional<ProcStatIdentity> const stat =
          read_proc_stat_identity(base::ProcessId(parsed_pid));
      if (!stat.has_value()) {
        continue;
      }
      by_ppid[stat->ppid.value()].push_back(DescendantProcessInfo{
          .pid = parsed_pid,
          .pgrp = stat->pgrp.value(),
          .state = stat->state,
      });
    }
    ::closedir(proc_dir);
  }

  std::vector<DescendantProcessInfo> descendants;
  std::unordered_set<pid_t> visited;
  std::vector<pid_t> queue;
  visited.insert(query.root_pid);
  queue.push_back(query.root_pid);

  auto push_if_new = [&](DescendantProcessInfo const& info) {
    if (visited.insert(info.pid).second) {
      queue.push_back(info.pid);
      if (info.state != 'Z' && info.state != 'X') {
        descendants.push_back(info);
      }
    }
  };

  if (query.direct_child > 0) {
    if (std::optional<ProcStatIdentity> const child_stat =
            read_proc_stat_identity(base::ProcessId(query.direct_child));
        child_stat.has_value()) {
      push_if_new(DescendantProcessInfo{
          .pid = query.direct_child,
          .pgrp = child_stat->pgrp.value(),
          .state = child_stat->state,
      });
    }
  }

  std::size_t q_idx = 0U;
  while (q_idx < queue.size()) {
    pid_t const parent = queue[q_idx++];
    auto const it = by_ppid.find(parent);
    if (it == by_ppid.end()) {
      continue;
    }
    for (DescendantProcessInfo const& child_info : it->second) {
      push_if_new(child_info);
    }
  }
  return descendants;
}

bool is_executable_regular_file(std::filesystem::path const& path) noexcept {
  struct stat info{};
  return ::stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
         ::access(path.c_str(), X_OK) == 0;
}

std::optional<std::filesystem::path> resolve_executable_on_path(std::string_view const command) {
  if (command.empty()) {
    return std::nullopt;
  }
  if (command.find('/') != std::string_view::npos) {
    std::filesystem::path candidate(command);
    if (is_executable_regular_file(candidate)) {
      return candidate;
    }
    return std::nullopt;
  }
  char const* const raw_path = std::getenv("PATH");
  std::string_view const path_env =
      (raw_path != nullptr && raw_path[0] != '\0') ? std::string_view(raw_path) : "/usr/bin:/bin";
  std::size_t pos = 0U;
  while (pos <= path_env.size()) {
    std::size_t const colon = path_env.find(':', pos);
    std::string_view const dir = (colon == std::string_view::npos)
                                     ? path_env.substr(pos)
                                     : path_env.substr(pos, colon - pos);
    std::filesystem::path candidate =
        (dir.empty() ? std::filesystem::path(".") : std::filesystem::path(dir)) / command;
    if (is_executable_regular_file(candidate)) {
      return candidate;
    }
    if (colon == std::string_view::npos) {
      break;
    }
    pos = colon + 1U;
  }
  return std::nullopt;
}

struct ParsedShebang {
  std::string interpreter;
  std::string arg;
};

std::optional<ParsedShebang> parse_script_shebang(std::filesystem::path const& path) {
  int const fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return std::nullopt;
  }
  std::array<char, 256> buf{};
  ssize_t const n = ::read(fd, buf.data(), buf.size());
  ::close(fd);
  if (n < 3 || buf[0] != '#' || buf[1] != '!') {
    return std::nullopt;
  }
  std::string_view line(buf.data() + 2, static_cast<std::size_t>(n - 2));
  if (std::size_t const nul = line.find('\0'); nul != std::string_view::npos) {
    line = line.substr(0U, nul);
  }
  if (std::size_t const nl = line.find('\n'); nl != std::string_view::npos) {
    line = line.substr(0U, nl);
  }
  while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
    line.remove_suffix(1U);
  }
  while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
    line.remove_prefix(1U);
  }
  if (line.empty()) {
    return std::nullopt;
  }
  std::size_t const sep = line.find_first_of(" \t");
  if (sep == std::string_view::npos) {
    return ParsedShebang{.interpreter = std::string(line), .arg = {}};
  }
  std::string interpreter(line.substr(0U, sep));
  std::string_view rest = line.substr(sep + 1U);
  while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
    rest.remove_prefix(1U);
  }
  return ParsedShebang{.interpreter = std::move(interpreter), .arg = std::string(rest)};
}

std::optional<std::vector<std::string>> split_simple_env_s_tokens(std::string_view const raw) {
  // Bail out to runtime /usr/bin/env tracing if quotes/escapes/variables appear so we never
  // misparse exotic env -S syntax.
  if (raw.find_first_of("'\"\\$") != std::string_view::npos) {
    return std::nullopt;
  }
  std::vector<std::string> tokens;
  std::size_t i = 0U;
  while (i < raw.size()) {
    while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t')) {
      ++i;
    }
    if (i >= raw.size()) {
      break;
    }
    std::size_t const start = i;
    while (i < raw.size() && raw[i] != ' ' && raw[i] != '\t') {
      ++i;
    }
    tokens.emplace_back(raw.substr(start, i - start));
  }
  return tokens;
}

void unwrap_env_and_shebang_args(std::vector<std::string>& args) {
  constexpr std::size_t MAX_UNWRAP_HOPS = 4U;
  for (std::size_t hop = 0U; hop < MAX_UNWRAP_HOPS && !args.empty(); ++hop) {
    std::string const base_name = std::filesystem::path(args[0]).filename().string();
    if (is_env_executable_name(base_name)) {
      std::vector<std::string> expanded;
      expanded.reserve(args.size());
      for (std::size_t i = 1U; i < args.size(); ++i) {
        expanded.push_back(args[i]);
      }
      struct EnvMutation {
        std::string key;
        std::optional<std::string> value;
      };
      std::vector<EnvMutation> mutations;
      std::size_t idx = 0U;
      bool can_unwrap = true;
      while (idx < expanded.size()) {
        std::string const& tok = expanded[idx];
        if (tok == "--") {
          ++idx;
          break;
        }
        if (tok == "-u" && (idx + 1U) < expanded.size()) {
          mutations.push_back({.key = expanded[idx + 1U], .value = std::nullopt});
          idx += 2U;
          continue;
        }
        if (tok == "-S" && (idx + 1U) < expanded.size()) {
          std::optional<std::vector<std::string>> const split =
              split_simple_env_s_tokens(expanded[idx + 1U]);
          if (!split.has_value()) {
            can_unwrap = false;
            break;
          }
          expanded.erase(expanded.begin() + static_cast<std::ptrdiff_t>(idx),
                         expanded.begin() + static_cast<std::ptrdiff_t>(idx + 2U));
          expanded.insert(expanded.begin() + static_cast<std::ptrdiff_t>(idx), split->begin(),
                          split->end());
          continue;
        }
        if (tok.starts_with("-S") && tok.size() > 2U) {
          std::optional<std::vector<std::string>> const split =
              split_simple_env_s_tokens(std::string_view(tok).substr(2U));
          if (!split.has_value()) {
            can_unwrap = false;
            break;
          }
          expanded.erase(expanded.begin() + static_cast<std::ptrdiff_t>(idx));
          expanded.insert(expanded.begin() + static_cast<std::ptrdiff_t>(idx), split->begin(),
                          split->end());
          continue;
        }
        if (tok.starts_with('-')) {
          can_unwrap = false;
          break;
        }
        if (std::size_t const eq = tok.find('='); eq != std::string::npos && eq > 0U) {
          mutations.push_back({.key = tok.substr(0U, eq), .value = tok.substr(eq + 1U)});
          ++idx;
          continue;
        }
        break;
      }
      if (!can_unwrap) {
        return;
      }
      for (EnvMutation const& mut : mutations) {
        if (mut.value.has_value()) {
          static_cast<void>(::setenv(mut.key.c_str(), mut.value->c_str(), 1));
        } else {
          static_cast<void>(::unsetenv(mut.key.c_str()));
        }
      }
      if (idx >= expanded.size()) {
        args.clear();
        return;
      }
      std::vector<std::string> next_args(
          std::make_move_iterator(expanded.begin() + static_cast<std::ptrdiff_t>(idx)),
          std::make_move_iterator(expanded.end()));
      args = std::move(next_args);
      continue;
    }

    std::optional<std::filesystem::path> const resolved = resolve_executable_on_path(args[0]);
    if (!resolved.has_value()) {
      return;
    }
    std::optional<ParsedShebang> const shebang = parse_script_shebang(*resolved);
    if (!shebang.has_value()) {
      return;
    }
    std::string const interp_base = std::filesystem::path(shebang->interpreter).filename().string();
    if (!is_env_executable_name(interp_base)) {
      return;
    }
    std::vector<std::string> rewritten;
    rewritten.reserve(args.size() + 2U);
    rewritten.push_back(shebang->interpreter);
    if (!shebang->arg.empty()) {
      rewritten.push_back(shebang->arg);
    }
    rewritten.push_back(resolved->string());
    for (std::size_t i = 1U; i < args.size(); ++i) {
      rewritten.push_back(std::move(args[i]));
    }
    args = std::move(rewritten);
  }
}

int run_verified_launch_command(std::span<char*> const arguments) {
  // Usage: workspace_parent --verified-launch <ticket> <claimed> <committed> <status> <dir> --
  //        <cmd> [args...]
  if (arguments.size() < 9U || std::string_view(arguments[7]) != "--") {
    return 2;
  }
  char const* const ticket_path = arguments[2];
  char const* const claimed_path = arguments[3];
  char const* const committed_path = arguments[4];
  char const* const status_path = arguments[5];
  char const* const target_dir = arguments[6];

  // Phase 1: atomically claim the parent's launch ticket. If the parent already timed out and
  // unlinked the ticket, abort immediately so no unregistered late-running provider can start.
  if (::rename(ticket_path, claimed_path) != 0) {
    return 125;
  }

  if (target_dir[0] != '\0' && ::chdir(target_dir) != 0) {
    write_verified_launch_status_atomic(status_path,
                                        std::string("cd_fail:") + std::strerror(errno));
    return 126;
  }

  std::vector<std::string> owned_args;
  owned_args.reserve(arguments.size() - 8U);
  for (std::size_t i = 8U; i < arguments.size(); ++i) {
    owned_args.emplace_back(arguments[i]);
  }
  if (owned_args.empty()) {
    write_verified_launch_status_atomic(status_path, "exec_fail:empty command");
    return 127;
  }

  // Unwrap attach_agent_initial_prompt's exact sh -c prompt-file loader so execvp targets the real
  // provider command directly. Defer unlinking the prompt file until after Phase 2 commit succeeds
  // so parent revocation still cleans it cleanly.
  std::optional<std::string> prompt_file_to_unlink;
  if (owned_args.size() >= 6U && owned_args[0] == "sh" && owned_args[1] == "-c" &&
      owned_args[2] == AGENT_PROMPT_FILE_LOADER_SCRIPT && owned_args[3] == "_") {
    std::string const prompt_file = owned_args[4];
    std::ifstream prompt_in(prompt_file, std::ios::binary);
    if (!prompt_in.is_open()) {
      write_verified_launch_status_atomic(status_path, "exec_fail:prompt file missing");
      return 127;
    }
    std::string prompt_contents((std::istreambuf_iterator<char>(prompt_in)),
                                std::istreambuf_iterator<char>());
    prompt_in.close();
    prompt_file_to_unlink = prompt_file;
    std::vector<std::string> unwrapped(std::make_move_iterator(owned_args.begin() + 5),
                                       std::make_move_iterator(owned_args.end()));
    unwrapped.push_back(std::move(prompt_contents));
    owned_args = std::move(unwrapped);
  }

  // R9-H4: Unwrap leading `env` wrappers AND `#!/usr/bin/env ...` script shebangs so unavailable
  // runtime dependencies fail execvp() directly with exact errno.
  unwrap_env_and_shebang_args(owned_args);
  if (owned_args.empty()) {
    write_verified_launch_status_atomic(status_path, "exec_fail:missing provider binary");
    return 127;
  }

  std::vector<char*> exec_argv;
  exec_argv.reserve(owned_args.size() + 1U);
  for (std::string& arg : owned_args) {
    exec_argv.push_back(arg.data());
  }
  exec_argv.push_back(nullptr);

  // R11-H4 + R12-H3 + R12-H4: Hook-confirmed zero-allowlist, zero-timer verified launch contract
  // with full subreaper process-tree ownership:
  // 1. Supervisor enables PR_SET_CHILD_SUBREAPER so wrappers that create new process groups (such
  //    as GNU `timeout`) or spawn descendants remain inside supervisor's process tree and are
  //    cleanly terminated & reaped on SIGTERM (launch timeout, provisional archive, stale handoff).
  // 2. Positive confirmation ("ok") requires a valid launch-bound provider lifecycle hook token
  //    (`<token>\n`) written by `workspace_parent --forward-agent-hook-event` to the private 0600
  //    per-launch FIFO after delivering a recognized provider hook to `MOE_AGENT_EVENT_SOCKET`.
  // 3. Clean exit (status 0) WITHOUT hook confirmation is reported separately as
  //    `"unconfirmed_clean_exit"` (NEVER `"ok"`), failing closed on masked-failure pipelines,
  //    cleanup wrappers, and conditional no-ops. Every nonzero exit, signal, pre-exec error, or
  //    silent unconfirmed hang likewise fails closed.
  static_cast<void>(::prctl(PR_SET_CHILD_SUBREAPER, 1UL, 0UL, 0UL, 0UL));
  pid_t const supervisor_pid = ::getpid();
  pid_t const supervisor_pgid = ::getpgrp();
  std::optional<ProcStatIdentity> const self_stat =
      read_proc_stat_identity(base::ProcessId(supervisor_pid));
  std::string committed_identity_text = std::to_string(supervisor_pgid);
  if (self_stat.has_value()) {
    committed_identity_text.push_back(' ');
    committed_identity_text.append(std::to_string(supervisor_pid));
    committed_identity_text.push_back(' ');
    committed_identity_text.append(std::to_string(self_stat->starttime));
  }
  committed_identity_text.push_back('\n');

  std::string const tmp_status_path = std::string(status_path) + ".tmp";
  int const status_fd =
      ::open(tmp_status_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (status_fd < 0) {
    int const saved = errno;
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }
  std::array<int, 2> exec_pipe{-1, -1};
  if (::pipe2(exec_pipe.data(), O_CLOEXEC) != 0) {
    int const saved = errno;
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }
  std::array<int, 2> sigchld_pipe{-1, -1};
  if (::pipe2(sigchld_pipe.data(), O_NONBLOCK | O_CLOEXEC) != 0) {
    int const saved = errno;
    ::close(exec_pipe[0]);
    ::close(exec_pipe[1]);
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }
  std::array<int, 2> sigterm_pipe{-1, -1};
  if (::pipe2(sigterm_pipe.data(), O_NONBLOCK | O_CLOEXEC) != 0) {
    int const saved = errno;
    ::close(sigchld_pipe[0]);
    ::close(sigchld_pipe[1]);
    ::close(exec_pipe[0]);
    ::close(exec_pipe[1]);
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }

  std::string const ack_fifo_path = std::string(committed_path) + ".ack";
  static_cast<void>(::unlink(ack_fifo_path.c_str()));
  if (::mkfifo(ack_fifo_path.c_str(), 0600) != 0) {
    int const saved = errno;
    ::close(sigterm_pipe[0]);
    ::close(sigterm_pipe[1]);
    ::close(sigchld_pipe[0]);
    ::close(sigchld_pipe[1]);
    ::close(exec_pipe[0]);
    ::close(exec_pipe[1]);
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }
  int ack_fifo_fd = ::open(ack_fifo_path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (ack_fifo_fd < 0) {
    int const saved = errno;
    static_cast<void>(::unlink(ack_fifo_path.c_str()));
    ::close(sigterm_pipe[0]);
    ::close(sigterm_pipe[1]);
    ::close(sigchld_pipe[0]);
    ::close(sigchld_pipe[1]);
    ::close(exec_pipe[0]);
    ::close(exec_pipe[1]);
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }

  std::string const ack_token = generate_verified_launch_ack_token();
  std::string const exec_basename = std::filesystem::path(exec_argv[0]).filename().string();
  std::string const arm_comm = (exec_basename.substr(0U, 15U) == "moe_vlaunch_ar")
                                   ? std::string("moe_vlaunch_a2")
                                   : std::string("moe_vlaunch_ar");
  constexpr char EXEC_ARMED_BYTE = 'A';
  constexpr char EXEC_CANCELED_BYTE = 'X';
  constexpr char EXEC_ERROR_BYTE = 'E';

  sigset_t block_set{};
  sigset_t prev_set{};
  sigemptyset(&block_set);
  sigaddset(&block_set, SIGINT);
  sigaddset(&block_set, SIGTERM);
  sigaddset(&block_set, SIGHUP);
  sigaddset(&block_set, SIGCHLD);
  static_cast<void>(::sigprocmask(SIG_BLOCK, &block_set, &prev_set));

  struct sigaction prev_sigchld_action{};
  struct sigaction sigchld_action{};
  sigchld_action.sa_handler = handle_verified_launch_sigchld;
  sigemptyset(&sigchld_action.sa_mask);
  sigchld_action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
  verified_launch_sigchld_write_fd = sigchld_pipe[1];
  bool sigchld_installed = (::sigaction(SIGCHLD, &sigchld_action, &prev_sigchld_action) == 0);

  struct sigaction prev_sigterm_action{};
  struct sigaction sigterm_action{};
  sigterm_action.sa_handler = handle_verified_launch_sigterm;
  sigemptyset(&sigterm_action.sa_mask);
  sigterm_action.sa_flags = SA_RESTART;
  verified_launch_sigterm_write_fd = sigterm_pipe[1];
  bool sigterm_installed =
      sigchld_installed && (::sigaction(SIGTERM, &sigterm_action, &prev_sigterm_action) == 0);

  // R14-H4: Also route SIGHUP (e.g., PTY teardown during multi-pane close/archive) through
  // sigterm_pipe so the subreaper supervisor sweeps and reaps even detached/hangup-resistant
  // descendants instead of dying silently on default SIGHUP.
  struct sigaction prev_sighup_action{};
  bool sighup_installed =
      sigterm_installed && (::sigaction(SIGHUP, &sigterm_action, &prev_sighup_action) == 0);

  if (!sigchld_installed || !sigterm_installed || !sighup_installed) {
    int const saved = errno;
    verified_launch_sigterm_write_fd = -1;
    verified_launch_sigchld_write_fd = -1;
    if (sighup_installed) {
      static_cast<void>(::sigaction(SIGHUP, &prev_sighup_action, nullptr));
    }
    if (sigterm_installed) {
      static_cast<void>(::sigaction(SIGTERM, &prev_sigterm_action, nullptr));
    }
    if (sigchld_installed) {
      static_cast<void>(::sigaction(SIGCHLD, &prev_sigchld_action, nullptr));
    }
    static_cast<void>(::sigprocmask(SIG_SETMASK, &prev_set, nullptr));
    ::close(ack_fifo_fd);
    static_cast<void>(::unlink(ack_fifo_path.c_str()));
    ::close(sigterm_pipe[0]);
    ::close(sigterm_pipe[1]);
    ::close(sigchld_pipe[0]);
    ::close(sigchld_pipe[1]);
    ::close(exec_pipe[0]);
    ::close(exec_pipe[1]);
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }

  pid_t const child = ::fork();
  if (child < 0) {
    int const saved = errno;
    verified_launch_sigterm_write_fd = -1;
    verified_launch_sigchld_write_fd = -1;
    static_cast<void>(::sigaction(SIGHUP, &prev_sighup_action, nullptr));
    static_cast<void>(::sigaction(SIGTERM, &prev_sigterm_action, nullptr));
    static_cast<void>(::sigaction(SIGCHLD, &prev_sigchld_action, nullptr));
    static_cast<void>(::sigprocmask(SIG_SETMASK, &prev_set, nullptr));
    ::close(ack_fifo_fd);
    static_cast<void>(::unlink(ack_fifo_path.c_str()));
    ::close(sigterm_pipe[0]);
    ::close(sigterm_pipe[1]);
    ::close(sigchld_pipe[0]);
    ::close(sigchld_pipe[1]);
    ::close(exec_pipe[0]);
    ::close(exec_pipe[1]);
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
    write_verified_launch_status_atomic(status_path,
                                        std::string("exec_fail:") + std::strerror(saved));
    return 127;
  }
  if (child == 0) {
    verified_launch_sigterm_write_fd = -1;
    verified_launch_sigchld_write_fd = -1;
    static_cast<void>(::sigaction(SIGHUP, &prev_sighup_action, nullptr));
    static_cast<void>(::sigaction(SIGTERM, &prev_sigterm_action, nullptr));
    static_cast<void>(::sigaction(SIGCHLD, &prev_sigchld_action, nullptr));
    ::close(status_fd);
    ::close(exec_pipe[0]);
    ::close(sigchld_pipe[0]);
    ::close(sigchld_pipe[1]);
    ::close(sigterm_pipe[0]);
    ::close(sigterm_pipe[1]);
    ::close(ack_fifo_fd);
    static_cast<void>(std::signal(SIGINT, SIG_DFL));
    static_cast<void>(std::signal(SIGTERM, SIG_DFL));
    static_cast<void>(std::signal(SIGHUP, SIG_DFL));
    static_cast<void>(::sigprocmask(SIG_SETMASK, &prev_set, nullptr));
    // Ensure direct child receives SIGTERM if supervisor is ever forcefully killed (SIGKILL).
    static_cast<void>(::prctl(PR_SET_PDEATHSIG, SIGTERM, 0UL, 0UL, 0UL));
    if (::getppid() != supervisor_pid) {
      ::_exit(125);
    }

    // Deterministic test hook: simulates child dying BEFORE Phase 2 commit.
    if (char const* const kill_file =
            std::getenv("MOE_TEST_VERIFIED_LAUNCH_KILL_BEFORE_COMMIT_FILE");
        has_value(kill_file) && ::access(kill_file, F_OK) == 0) {
      ::_exit(99);
    }

    // Deterministic test hook: holds execution between Phase 1 (claimed) and Phase 2 (committed)
    // to prove parent revocation of claimed_path prevents provider exec.
    if (char const* const pause_file = std::getenv("MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE");
        has_value(pause_file)) {
      auto const pause_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      while (::access(pause_file, F_OK) == 0 && std::chrono::steady_clock::now() < pause_deadline) {
        ::poll(nullptr, 0, 10);
      }
    }

    // Record supervisor PGID + PID + starttime into the already-existing claimed_path (NO O_CREAT)
    // so if parent already revoked claimed_path we abort without recreating it.
    int const claimed_fd = ::open(claimed_path, O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC);
    if (claimed_fd < 0) {
      static_cast<void>(::write(exec_pipe[1], &EXEC_CANCELED_BYTE, 1U));
      ::close(exec_pipe[1]);
      ::_exit(125);
    }
    bool const wrote_identity = write_fd_all(claimed_fd, committed_identity_text);
    ::close(claimed_fd);
    if (!wrote_identity) {
      static_cast<void>(::write(exec_pipe[1], &EXEC_CANCELED_BYTE, 1U));
      ::close(exec_pipe[1]);
      ::_exit(125);
    }

    // Phase 2 (atomic commit barrier immediately before execvp): if parent already unlinked
    // claimed_path, rename() fails with ENOENT and we NEVER call execvp().
    if (::rename(claimed_path, committed_path) != 0) {
      static_cast<void>(::write(exec_pipe[1], &EXEC_CANCELED_BYTE, 1U));
      ::close(exec_pipe[1]);
      ::_exit(125);
    }
    if (prompt_file_to_unlink.has_value()) {
      static_cast<void>(::unlink(prompt_file_to_unlink->c_str()));
    }

    auto write_atomic_error = [&](int const err_code) noexcept {
      std::array<char, 1U + sizeof(int)> err_msg{};
      err_msg[0] = EXEC_ERROR_BYTE;
      std::memcpy(err_msg.data() + 1U, &err_code, sizeof(err_code));
      static_cast<void>(::write(exec_pipe[1], err_msg.data(), err_msg.size()));
    };
    char const* const fail_prctl_file = std::getenv("MOE_TEST_VERIFIED_LAUNCH_FAIL_PRCTL_FILE");
    bool const simulate_prctl_fail =
        has_value(fail_prctl_file) && ::access(fail_prctl_file, F_OK) == 0;
    if (simulate_prctl_fail || ::prctl(PR_SET_NAME, arm_comm.c_str(), 0UL, 0UL, 0UL) != 0) {
      int const prctl_err = simulate_prctl_fail ? EPERM : errno;
      write_atomic_error(prctl_err);
      ::close(exec_pipe[1]);
      ::_exit(127);
    }
    if (::write(exec_pipe[1], &EXEC_ARMED_BYTE, 1U) != 1) {
      ::close(exec_pipe[1]);
      ::_exit(127);
    }

    // Deterministic Round 6 test hook: simulates child dying AFTER writing 'A' and BEFORE execvp()!
    if (char const* const kill_arm = std::getenv("MOE_TEST_VERIFIED_LAUNCH_KILL_AFTER_ARM_FILE");
        has_value(kill_arm) && ::access(kill_arm, F_OK) == 0) {
      ::_exit(98);
    }

    // Export the per-launch ack FIFO and token strictly after arming and right before execvp() so
    // any real provider hook anywhere in the launched process tree confirms launch positively.
    if (::setenv("MOE_VERIFIED_LAUNCH_ACK_FIFO", ack_fifo_path.c_str(), 1) != 0 ||
        ::setenv("MOE_VERIFIED_LAUNCH_ACK_TOKEN", ack_token.c_str(), 1) != 0) {
      int const env_err = errno;
      static_cast<void>(::write(exec_pipe[1], &env_err, sizeof(env_err)));
      ::close(exec_pipe[1]);
      ::_exit(127);
    }

    // Deterministic Round 7/8 test hook: constrains child address space immediately before execvp()
    // so kernel/loader fatal ELF mapping failure after begin_new_exec() can be verified.
    if (char const* const rlimit_str = std::getenv("MOE_TEST_VERIFIED_LAUNCH_RLIMIT_AS_BYTES");
        has_value(rlimit_str)) {
      std::uint64_t limit_bytes = 0U;
      std::string_view const limit_view(rlimit_str);
      auto const [ptr, ec] =
          std::from_chars(limit_view.data(), limit_view.data() + limit_view.size(), limit_bytes);
      if (ec == std::errc{} && ptr == limit_view.data() + limit_view.size() && limit_bytes > 0U) {
        rlimit const lim{
            .rlim_cur = static_cast<rlim_t>(limit_bytes),
            .rlim_max = static_cast<rlim_t>(limit_bytes),
        };
        static_cast<void>(::setrlimit(RLIMIT_AS, &lim));
      }
    }

    ::execvp(exec_argv[0], exec_argv.data());
    int const exec_err = errno;
    static_cast<void>(::write(exec_pipe[1], &exec_err, sizeof(exec_err)));
    ::close(exec_pipe[1]);
    ::_exit(127);
  }

  // Supervisor ignores SIGINT (so Ctrl-C reaches the interactive foreground provider), handles
  // SIGTERM (via sigterm_pipe so cancellation tears down the entire subreaper descendant tree,
  // including process-group-changing wrappers such as `timeout`), monitors exec_pipe + ack FIFO +
  // SIGCHLD self-pipe without timers or allowlists, writes status atomically, and reaps child
  // before returning control to the pane shell.
  static_cast<void>(std::signal(SIGINT, SIG_IGN));
  static_cast<void>(::sigprocmask(SIG_SETMASK, &prev_set, nullptr));
  ::close(exec_pipe[1]);

  int const exec_flags = ::fcntl(exec_pipe[0], F_GETFL, 0);
  if (exec_flags >= 0) {
    static_cast<void>(::fcntl(exec_pipe[0], F_SETFL, exec_flags | O_NONBLOCK));
  }

  std::array<char, 1U + sizeof(int)> pipe_buf{};
  std::size_t received = 0U;
  bool exec_pipe_eof = false;
  bool child_reaped = false;
  bool wait_failed = false;
  bool exec_image_replaced = false;
  bool ack_token_matched = false;
  bool provider_confirmed = false;
  bool terminate_requested = false;
  int wstatus = 0;
  std::string ack_buffer;

  auto cleanup_ack_channel = [&]() noexcept {
    if (ack_fifo_fd >= 0) {
      ::close(ack_fifo_fd);
      ack_fifo_fd = -1;
    }
    static_cast<void>(::unlink(ack_fifo_path.c_str()));
  };

  auto cleanup_signal_channels = [&]() noexcept {
    if (sighup_installed) {
      static_cast<void>(::sigaction(SIGHUP, &prev_sighup_action, nullptr));
      sighup_installed = false;
    }
    if (sigterm_installed) {
      verified_launch_sigterm_write_fd = -1;
      static_cast<void>(::sigaction(SIGTERM, &prev_sigterm_action, nullptr));
      sigterm_installed = false;
    }
    if (sigchld_installed) {
      verified_launch_sigchld_write_fd = -1;
      static_cast<void>(::sigaction(SIGCHLD, &prev_sigchld_action, nullptr));
      sigchld_installed = false;
    }
    if (sigterm_pipe[0] >= 0) {
      ::close(sigterm_pipe[0]);
      sigterm_pipe[0] = -1;
    }
    if (sigterm_pipe[1] >= 0) {
      ::close(sigterm_pipe[1]);
      sigterm_pipe[1] = -1;
    }
    if (sigchld_pipe[0] >= 0) {
      ::close(sigchld_pipe[0]);
      sigchld_pipe[0] = -1;
    }
    if (sigchld_pipe[1] >= 0) {
      ::close(sigchld_pipe[1]);
      sigchld_pipe[1] = -1;
    }
  };

  auto drain_exec_pipe = [&]() noexcept {
    while (!exec_pipe_eof) {
      std::array<char, 16> scratch{};
      ssize_t const n = ::read(exec_pipe[0], scratch.data(), scratch.size());
      if (n > 0) {
        auto const count = static_cast<std::size_t>(n);
        for (std::size_t i = 0U; i < count && received < pipe_buf.size(); ++i) {
          pipe_buf[received++] = scratch[i];
        }
        continue;
      }
      if (n == 0) {
        exec_pipe_eof = true;
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      exec_pipe_eof = true;
      break;
    }
  };

  auto drain_ack_fifo = [&]() {
    constexpr std::size_t MAX_ACK_BUFFER_BYTES = 4096U;
    std::array<char, 256> chunk{};
    while (ack_fifo_fd >= 0) {
      ssize_t const n = ::read(ack_fifo_fd, chunk.data(), chunk.size());
      if (n > 0) {
        auto const count = static_cast<std::size_t>(n);
        if (ack_buffer.size() + count > MAX_ACK_BUFFER_BYTES) {
          ack_buffer.clear();
        }
        ack_buffer.append(chunk.data(), count);
        std::size_t nl = ack_buffer.find('\n');
        while (nl != std::string::npos) {
          std::string_view line(ack_buffer.data(), nl);
          if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1U);
          }
          if (line == ack_token) {
            ack_token_matched = true;
          }
          ack_buffer.erase(0U, nl + 1U);
          nl = ack_buffer.find('\n');
        }
        continue;
      }
      if (n < 0 && errno == EINTR) {
        continue;
      }
      break;
    }
  };

  auto drain_pipe = [](int const fd) noexcept -> bool {
    bool read_any = false;
    std::array<char, 64> drain_buf{};
    while (fd >= 0) {
      ssize_t const n = ::read(fd, drain_buf.data(), drain_buf.size());
      if (n > 0) {
        read_any = true;
        continue;
      }
      if (n < 0 && errno == EINTR) {
        continue;
      }
      break;
    }
    return read_any;
  };

  auto probe_child_exit = [&]() {
    while (!child_reaped) {
      siginfo_t info{};
      int const wr = ::waitid(P_PID, static_cast<id_t>(child), &info, WEXITED | WNOHANG | WNOWAIT);
      if (wr == 0) {
        if (info.si_pid == 0) {
          return;
        }
        // Inspect unreaped zombie /proc/<child>/comm strictly BEFORE reaping so we have positive
        // kernel proof whether execve() replaced `arm_comm`.
        std::optional<std::string> const child_comm = read_proc_comm(child);
        exec_image_replaced = child_comm.has_value() && *child_comm != arm_comm;
        while (::waitpid(child, &wstatus, 0) < 0) {
          if (errno != EINTR) {
            wait_failed = true;
            break;
          }
        }
        child_reaped = true;
        return;
      }
      if (errno == EINTR) {
        continue;
      }
      wait_failed = true;
      child_reaped = true;
      return;
    }
  };

  // Returns true if the kernel reports at least one remaining live child or subreaped descendant.
  auto reap_any_exited_children = [&]() noexcept -> bool {
    bool has_live_children = false;
    while (true) {
      int st = 0;
      pid_t const reaped = ::waitpid(-1, &st, WNOHANG);
      if (reaped > 0) {
        if (reaped == child) {
          child_reaped = true;
          wstatus = st;
        }
        continue;
      }
      if (reaped == 0) {
        has_live_children = true;
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    return has_live_children;
  };

  auto has_any_live_descendants = [&]() -> bool {
    if (reap_any_exited_children()) {
      return true;
    }
    if (!child_reaped) {
      return true;
    }
    return !collect_live_descendant_processes(
                DescendantTreeQuery{.root_pid = supervisor_pid, .direct_child = 0})
                .empty();
  };

  auto terminate_descendant_tree = [&]() {
    if (!has_any_live_descendants()) {
      return;
    }
    auto signal_tree = [&](int const sig) -> std::size_t {
      std::vector<DescendantProcessInfo> const descendants =
          collect_live_descendant_processes(DescendantTreeQuery{
              .root_pid = supervisor_pid, .direct_child = child_reaped ? 0 : child});
      std::unordered_set<pid_t> signaled_pgids;
      for (DescendantProcessInfo const& info : descendants) {
        if (info.pgrp > 1 && info.pgrp != supervisor_pgid &&
            signaled_pgids.insert(info.pgrp).second) {
          static_cast<void>(::kill(-info.pgrp, sig));
        }
      }
      for (DescendantProcessInfo const& info : descendants) {
        static_cast<void>(::kill(info.pid, sig));
      }
      if (!child_reaped) {
        static_cast<void>(::kill(child, sig));
      }
      return descendants.size();
    };

    static_cast<void>(signal_tree(SIGTERM));
    auto const grace_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (std::chrono::steady_clock::now() < grace_deadline) {
      if (!has_any_live_descendants()) {
        return;
      }
      pollfd pfd{.fd = sigchld_pipe[0], .events = POLLIN, .revents = 0};
      int const ready = ::poll(&pfd, 1U, 25);
      if (ready > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        static_cast<void>(drain_pipe(sigchld_pipe[0]));
      }
    }

    // Escalate to SIGKILL for any surviving descendants (including PGID-changing wrappers or
    // backgrounded children that ignored SIGTERM) and reap all subreaped children until ECHILD or
    // bounded safety deadline.
    auto const kill_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (std::chrono::steady_clock::now() < kill_deadline) {
      std::size_t const remaining = signal_tree(SIGKILL);
      if (!has_any_live_descendants() && remaining == 0U) {
        break;
      }
      pollfd pfd{.fd = sigchld_pipe[0], .events = POLLIN, .revents = 0};
      int const ready = ::poll(&pfd, 1U, 20);
      if (ready > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        static_cast<void>(drain_pipe(sigchld_pipe[0]));
      }
    }
    static_cast<void>(reap_any_exited_children());
  };

  while (!provider_confirmed && !child_reaped && !terminate_requested) {
    if (drain_pipe(sigterm_pipe[0])) {
      terminate_requested = true;
      break;
    }
    drain_exec_pipe();
    drain_ack_fifo();
    probe_child_exit();
    if (child_reaped) {
      break;
    }
    if (ack_token_matched && exec_pipe_eof) {
      if (received == 1U && pipe_buf[0] == EXEC_ARMED_BYTE) {
        provider_confirmed = true;
      }
      break;
    }

    std::array<pollfd, 4> fds{};
    nfds_t nfds = 0U;
    int exec_poll_idx = -1;
    int ack_poll_idx = -1;
    int sigchld_poll_idx = -1;
    int sigterm_poll_idx = -1;
    if (!exec_pipe_eof) {
      exec_poll_idx = static_cast<int>(nfds);
      fds[nfds++] = pollfd{.fd = exec_pipe[0], .events = POLLIN, .revents = 0};
    }
    ack_poll_idx = static_cast<int>(nfds);
    fds[nfds++] = pollfd{.fd = ack_fifo_fd, .events = POLLIN, .revents = 0};
    sigchld_poll_idx = static_cast<int>(nfds);
    fds[nfds++] = pollfd{.fd = sigchld_pipe[0], .events = POLLIN, .revents = 0};
    sigterm_poll_idx = static_cast<int>(nfds);
    fds[nfds++] = pollfd{.fd = sigterm_pipe[0], .events = POLLIN, .revents = 0};

    int const ready = ::poll(fds.data(), nfds, -1);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      wait_failed = true;
      break;
    }
    if (sigterm_poll_idx >= 0 &&
        (fds[sigterm_poll_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      if (drain_pipe(sigterm_pipe[0])) {
        terminate_requested = true;
      }
    }
    if (sigchld_poll_idx >= 0 &&
        (fds[sigchld_poll_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      static_cast<void>(drain_pipe(sigchld_pipe[0]));
    }
    if (exec_poll_idx >= 0 && (fds[exec_poll_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      drain_exec_pipe();
    }
    if (ack_poll_idx >= 0 && (fds[ack_poll_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      drain_ack_fifo();
    }
  }

  // R12-H3: A fast-exiting provider that ALREADY emitted a recognized launch-bound hook token
  // before exiting cleanly (status 0) is confirmed ("ok"). A clean exit 0 WITHOUT hook
  // confirmation is NEVER confirmed as "ok" — it is emitted separately as "unconfirmed_clean_exit".
  if (child_reaped && !wait_failed && !terminate_requested) {
    drain_exec_pipe();
    drain_ack_fifo();
    if (ack_token_matched && received == 1U && pipe_buf[0] == EXEC_ARMED_BYTE &&
        exec_image_replaced && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) {
      provider_confirmed = true;
    }
  }

  cleanup_ack_channel();
  ::close(exec_pipe[0]);

  bool const canceled = (received >= 1U && pipe_buf[0] == EXEC_CANCELED_BYTE);
  char const* const watcher_fail_env = std::getenv("MOE_TEST_VERIFIED_LAUNCH_WATCHER_FAIL_FILE");
  bool const suppress_status = has_value(watcher_fail_env) && ::access(watcher_fail_env, F_OK) == 0;
  bool const launch_confirmed = provider_confirmed && !terminate_requested && !canceled &&
                                received == 1U && pipe_buf[0] == EXEC_ARMED_BYTE;

  // R13-H2: On EVERY unsuccessful launch completion (clean unconfirmed exit, nonzero wrapper exit,
  // signal exit, exec failure, cancellation, or SIGTERM), sweep and reap ALL surviving descendants
  // (such as backgrounded children adopted by our subreaper) BEFORE publishing the failure status
  // so no unregistered background process can survive or overlap a subsequent retry.
  if (!launch_confirmed && !suppress_status) {
    terminate_descendant_tree();
  }

  if (canceled || suppress_status) {
    ::close(status_fd);
    static_cast<void>(::unlink(tmp_status_path.c_str()));
  } else {
    std::string payload;
    if (launch_confirmed) {
      payload = "ok";
    } else if (terminate_requested) {
      payload = "exec_fail:provider launch terminated";
    } else if (received == 1U + sizeof(int) &&
               (pipe_buf[0] == EXEC_ARMED_BYTE || pipe_buf[0] == EXEC_ERROR_BYTE)) {
      int exec_errno = 0;
      std::memcpy(&exec_errno, pipe_buf.data() + 1U, sizeof(exec_errno));
      payload = std::string("exec_fail:") + std::strerror(exec_errno);
    } else if (received >= 1U && pipe_buf[0] == EXEC_ERROR_BYTE) {
      payload = "exec_fail:helper failed while arming exec";
    } else if (received == 1U && pipe_buf[0] == EXEC_ARMED_BYTE) {
      if (child_reaped && !exec_image_replaced) {
        payload = "exec_fail:helper exited after arm before exec";
      } else if (child_reaped && WIFSIGNALED(wstatus)) {
        payload = "exec_fail:provider terminated by signal " + std::to_string(WTERMSIG(wstatus)) +
                  " during launch";
      } else if (child_reaped && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) {
        payload = "unconfirmed_clean_exit";
      } else if (child_reaped && WIFEXITED(wstatus)) {
        payload = "exec_fail:provider exited with status " + std::to_string(WEXITSTATUS(wstatus)) +
                  " during launch";
      } else {
        payload = "exec_fail:provider launch was not confirmed";
      }
    } else {
      payload = "exec_fail:helper exited before commit";
    }
    bool const wrote = write_fd_all(status_fd, payload);
    ::close(status_fd);
    if (!wrote || ::rename(tmp_status_path.c_str(), status_path) != 0) {
      static_cast<void>(::unlink(tmp_status_path.c_str()));
    }
  }

  if (terminate_requested) {
    terminate_descendant_tree();
    cleanup_signal_channels();
    return 128 + SIGTERM;
  }
  if (!launch_confirmed && (!suppress_status || child_reaped)) {
    terminate_descendant_tree();
    cleanup_signal_channels();
    if (WIFEXITED(wstatus)) {
      return WEXITSTATUS(wstatus);
    }
    if (WIFSIGNALED(wstatus)) {
      return 128 + WTERMSIG(wstatus);
    }
    return 1;
  }

  // Phase B (R12-H4 + R13-H2): Keep owning the verified process tree until BOTH the direct child
  // AND every subreaped descendant have exited, while continuing to monitor SIGTERM so confirmed
  // wrappers that exit early while their provider continues running stay cleanly cancellable by
  // MOE (timeouts, provisional archive, stale handoff, and session archive).
  while (true) {
    if (drain_pipe(sigterm_pipe[0])) {
      terminate_descendant_tree();
      cleanup_signal_channels();
      return 128 + SIGTERM;
    }
    if (!has_any_live_descendants()) {
      break;
    }
    std::array<pollfd, 2> wait_fds{
        pollfd{.fd = sigchld_pipe[0], .events = POLLIN, .revents = 0},
        pollfd{.fd = sigterm_pipe[0], .events = POLLIN, .revents = 0},
    };
    int const poll_timeout_ms = child_reaped ? 250 : -1;
    int const ready = ::poll(wait_fds.data(), wait_fds.size(), poll_timeout_ms);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    if ((wait_fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      if (drain_pipe(sigterm_pipe[0])) {
        terminate_descendant_tree();
        cleanup_signal_channels();
        return 128 + SIGTERM;
      }
    }
    if ((wait_fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      static_cast<void>(drain_pipe(sigchld_pipe[0]));
    }
  }
  static_cast<void>(reap_any_exited_children());
  cleanup_signal_channels();
  if (WIFEXITED(wstatus)) {
    return WEXITSTATUS(wstatus);
  }
  if (WIFSIGNALED(wstatus)) {
    return 128 + WTERMSIG(wstatus);
  }
  return 1;
}

int run_exec_agent_command(std::span<char*> const arguments) {
  if (arguments.size() < 3U) {
    std::cerr << "usage: workspace_parent --exec-agent <claude|codex|antigravity> [-- args...]\n";
    return 2;
  }
  std::string_view const raw_provider(arguments[2]);
  std::optional<AgentProvider> provider = parse_agent_provider_wire_name(raw_provider);
  if (!provider.has_value() && raw_provider == "agy") {
    provider = AgentProvider::ANTIGRAVITY;
  }
  if (!provider.has_value()) {
    std::cerr << "workspace_parent: unknown agent provider: " << raw_provider << '\n';
    return 2;
  }

  std::size_t arg_index = 3U;
  if (arg_index < arguments.size() && std::string_view(arguments[arg_index]) == "--") {
    ++arg_index;
  }
  std::vector<std::string> user_args;
  user_args.reserve(arguments.size() - arg_index);
  for (; arg_index < arguments.size(); ++arg_index) {
    user_args.emplace_back(arguments[arg_index]);
  }

  std::string const provider_name(agent_provider_wire_name(*provider));
  if (setenv("MOE_AGENT_PROVIDER", provider_name.c_str(), 1) != 0) {
    std::cerr << "workspace_parent: failed to set MOE_AGENT_PROVIDER: " << std::strerror(errno)
              << '\n';
    return 126;
  }
  if (*provider == AgentProvider::ANTIGRAVITY) {
    static_cast<void>(setenv("AGY_CLI_OSC7501", "on", 1));
  }

  std::filesystem::path forwarder;
  if (has_value(std::getenv("MOE_AGENT_EVENT_SOCKET"))) {
    if (char const* const env_forwarder = std::getenv("MOE_AGENT_HOOK_FORWARDER");
        has_value(env_forwarder)) {
      forwarder = env_forwarder;
    } else {
      forwarder = current_parent_executable();
    }
  }

  if (should_register_cli_agent_launch(*provider, user_args) &&
      !has_value(std::getenv("MOE_AGENT_LAUNCH_ID"))) {
    if (std::optional<std::string> const launch_id = register_cli_agent_launch(provider_name);
        launch_id.has_value()) {
      static_cast<void>(setenv("MOE_AGENT_LAUNCH_ID", launch_id->c_str(), 1));
    }
  }

  std::error_code cwd_error;
  std::filesystem::path const cwd = std::filesystem::current_path(cwd_error);
  std::filesystem::path const workspace_path =
      cwd_error == std::error_code{} ? cwd : std::filesystem::path{};
  if (std::optional<AgentRepositoryScope> const repo_scope =
          resolve_agent_repository_scope(workspace_path);
      repo_scope.has_value()) {
    static_cast<void>(setenv("MOE_REPOSITORY_ROOT", repo_scope->repository_root.c_str(), 1));
  } else {
    static_cast<void>(::unsetenv("MOE_REPOSITORY_ROOT"));
  }

  AgentProviderCommands const commands = configured_agent_provider_commands();
  std::vector<std::string> const exec_command =
      build_cli_agent_exec_command(CliAgentExecCommandRequest{
          .provider = *provider,
          .configured_command = agent_launch_command(*provider, commands),
          .user_args = std::move(user_args),
          .event_forwarder_executable = std::move(forwarder),
          .codex_hook_mode = configured_codex_hook_injection_mode(),
          .workspace_path = workspace_path,
      });

  std::vector<char*> argv;
  argv.reserve(exec_command.size() + 1U);
  for (std::string const& part : exec_command) {
    argv.push_back(const_cast<char*>(part.c_str()));
  }
  argv.push_back(nullptr);

  ::execvp(argv[0], argv.data());
  std::cerr << "workspace_parent: failed to exec " << exec_command.front() << ": "
            << std::strerror(errno) << '\n';
  return 127;
}

}  // namespace

int run_workspace_parent() {
  stop_requested = 0;
  std::signal(SIGTERM, handle_stop_signal);
  std::signal(SIGINT, handle_stop_signal);
  std::signal(SIGHUP, handle_stop_signal);

  // Clear per-pane / per-agent env vars inherited when launching moe from inside another moe
  // instance or agent shell so panes in this instance always wire cleanly to this server.
  static_cast<void>(::unsetenv("MOE_AGENT_LAUNCH_ID"));
  static_cast<void>(::unsetenv("MOE_AGENT_PROVIDER"));
  static_cast<void>(::unsetenv("MOE_TRAY_KEY"));
  static_cast<void>(::unsetenv("MOE_PANE_ID"));
  static_cast<void>(::unsetenv("MOE_ORIG_ZDOTDIR"));
  static_cast<void>(::unsetenv("MOE_SPAWN_DEPTH"));
  static_cast<void>(::unsetenv("MOE_LEDGER_ITEM_ID"));
  static_cast<void>(::unsetenv("MOE_REPOSITORY_ROOT"));

  struct ShellIntegrationCleanupGuard {
    ~ShellIntegrationCleanupGuard() { cleanup_shell_integration_dir(); }
  };
  ShellIntegrationCleanupGuard const shell_integration_cleanup;

  if (!configure_terminal_environment()) {
    return 126;
  }

  RawTerminalModeGuard const raw_terminal(PARENT_INPUT_DESCRIPTOR);
  TerminalSize last_size = terminal_size_from(PARENT_OUTPUT_DESCRIPTOR);
  ParentInputDecoder input_decoder;
  std::optional<base::FileDescriptor> const parent_status_descriptor =
      inherited_descriptor_from_environment(PARENT_STATUS_DESCRIPTOR_ENVIRONMENT);
  std::optional<base::FileDescriptor> const parent_view_descriptor =
      inherited_descriptor_from_environment(PARENT_VIEW_DESCRIPTOR_ENVIRONMENT);
  ParentChannels const channels{
      .status = parent_status_descriptor,
      .view = parent_view_descriptor,
  };
  bool const browser_pane_view = parent_view_descriptor.has_value();
  std::string parent_view_buffer;
  std::filesystem::path const parent_executable = current_parent_executable();
  std::filesystem::path const protected_worktree_path =
      std::filesystem::weakly_canonical(std::filesystem::current_path());

  std::unique_ptr<AgentProviderEventChannel> event_channel =
      AgentProviderEventChannel::start(parent_executable);
  std::string const fzf_executable = configured_fzf_executable();
  AgentSessionTimestamp const start_now = current_agent_timestamp();
  AgentContext agent{
      .event_channel = std::move(event_channel),
      .runtime =
          AgentSessionRuntime::load_or_recover(AgentSessionRegistryStore::default_path(),
                                               configured_agent_provider_commands(), start_now),
      .overlay = nullptr,
      .fzf_executable = fzf_executable,
      .browser_document_visible = false,
      .visible_tray_key = {},
      .visible_panes = {},
      .mobile_document_visible = false,
      .mobile_visible_tray_key = {},
      .mobile_visible_pane = std::nullopt,
      .mobile_visibility_expires_at = {},
      .pane_status_parsers = {},
      .pending_kills = {},
      .pending_delayed_writes = {},
      .pending_pane_pastes = {},
      .pending_launches = {},
      .revoked_handoff_launch_ids = {},
      .confirmed_verified_launches = {},
      .confirmed_verified_launches_by_pane = {},
      .last_maintenance_at = start_now,
      .pending_tray_launch = std::nullopt,
      .pending_existing_session_quote = std::nullopt,
      .last_preview_redraw_at = {},
      .preview_redraw_dirty = false,
  };
  static_cast<void>(cleanup_stale_prompt_files());
  std::unique_ptr<WorkspaceIpcChannel> ipc_channel = WorkspaceIpcChannel::start();
  std::optional<EditorIntegrationPaths> const editor_scripts = ensure_editor_integration_scripts();
  std::optional<PaneInitScriptPaths> const pane_init_scripts = ensure_pane_init_scripts();
  std::filesystem::path const login_shell = configured_login_shell();
  std::vector<std::string> shell_env{
      "MOE_AGENT_EVENT_SOCKET=" + agent.event_channel->socket_path().string(),
      "MOE_AGENT_HOOK_FORWARDER=" + parent_executable.string(),
      "MOE_WORKSPACE_SOCKET=" + ipc_channel->socket_path().string(),
      "MOE_WORKSPACE_HELPER=" + parent_executable.string(),
      "AGY_CLI_OSC7501=on",
  };
  if (editor_scripts.has_value()) {
    shell_env.push_back("MOE_NVIM_INTEGRATION=" + editor_scripts->nvim_script.string());
    shell_env.push_back("MOE_VIM_INTEGRATION=" + editor_scripts->vim_script.string());
  }
  if (pane_init_scripts.has_value()) {
    std::filesystem::path const& init_script = login_shell.filename() == "fish"
                                                   ? pane_init_scripts->fish_script
                                                   : pane_init_scripts->posix_script;
    shell_env.push_back("MOE_PANE_INIT_SCRIPT=" + init_script.string());
    if (!pane_init_scripts->bin_directory.empty()) {
      shell_env.push_back("MOE_BIN_DIR=" + pane_init_scripts->bin_directory.string());
      char const* const existing_path = std::getenv("PATH");
      if (has_value(existing_path)) {
        shell_env.push_back("PATH=" + pane_init_scripts->bin_directory.string() + ":" +
                            existing_path);
      } else {
        shell_env.push_back("PATH=" + pane_init_scripts->bin_directory.string());
      }
    }
  }
  std::filesystem::path const worktree_registry_path =
      WorktreeRegistryStore::default_registry_path();
  std::string const git_executable = configured_git_executable();
  WorkspaceServices services{
      .clipboard =
          ClipboardContext{
              .manager = ClipboardManager::load_or_recover(ClipboardStore::default_directory()),
              .overlay = nullptr,
              .parent_executable = parent_executable,
              .fzf_executable = fzf_executable,
          },
      .ledger =
          LedgerContext{
              .manager = LedgerManager::load_or_recover(LedgerStore::default_directory()),
              .overlay = nullptr,
              .fzf_executable = fzf_executable,
          },
      .discussion =
          DiscussionContext{
              .manager = DiscussionManager::load_or_recover(DiscussionStore::default_path(),
                                                            configured_discussion_provider_config(),
                                                            current_discussion_timestamp()),
              .queue = UnifiedQueueCoordinator(),
              .pending_creates = {},
          },
      .file_search = {},
      .ipc = std::move(ipc_channel),
      .editor_scripts = editor_scripts,
      .search_editor_overlay = nullptr,
      .search_history =
          SelectionSearchHistory::load_or_recover(SelectionSearchHistory::default_store_path()),
      .search_history_overlay = nullptr,
      .search_history_overlay_queries = {},
      .parent_executable = parent_executable,
      .protected_worktree_path = protected_worktree_path,
      .worktree_registry_path = worktree_registry_path,
      .git_executable = git_executable,
      .known_worktrees_mtime = std::nullopt,
      .known_repositories = {},
      .known_worktrees = {},
      .tracked_worktrees = {},
      .worktree_display = {},
      .known_live_worktree_branches = {},
      .pending_tray_provisions = {},
      .host_resources = HostResourceSampler(),
  };
  refresh_known_worktrees_if_changed(services);
  static_cast<void>(sync_agent_session_tray_labels(agent, services));
  // R5-M3: Even if the agent registry was corrupted and recovered from scratch, never allocate an
  // agent ID that aliases a surviving discussion's historical bound implementer session ID.
  for (Discussion const* const discussion : services.discussion.manager.all_discussions()) {
    if (discussion != nullptr && discussion->bound_implementer_session_id.has_value()) {
      agent.runtime.record_historical_session_id_floor(*discussion->bound_implementer_session_id);
    }
  }
  // R11-M5: Restore persisted mixed Discussion + Agent priority order across parent restart.
  services.discussion.queue.restore_persisted_priority_order(
      services.discussion.manager.persisted_priority_order(), agent.runtime,
      services.discussion.manager);
  static_cast<void>(services.host_resources.sample());
  ClipboardContext& clipboard = services.clipboard;
  auto last_clipboard_poll_at = std::chrono::steady_clock::now();
  auto last_agent_process_poll_at = last_clipboard_poll_at;
  auto last_host_resources_poll_at = last_clipboard_poll_at;
  bool host_cpu_baseline_pending = !services.host_resources.latest().cpu_percent.has_value();

  std::unique_ptr<TrayManager> trays = TrayManager::start(TrayConfig{
      .command = interactive_shell_command(login_shell),
      .working_directory = configured_home_directory(),
      .initial_size = last_size,
      .estimate_layout_sizes = !parent_view_descriptor.has_value(),
      .shell_environment = std::move(shell_env),
  });
  ParentCommandDispatcher command_dispatcher(*trays,
                                             ParentCommandDispatcherConfig{
                                                 .parent_executable = parent_executable,
                                                 .protected_worktree_path = protected_worktree_path,
                                                 .worktree_registry_path = worktree_registry_path,
                                                 .git_executable = git_executable,
                                                 .fzf_executable = fzf_executable,
                                                 .confirm_last_pane_close = browser_pane_view,
                                             });
  publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);

  auto reconcile_exited_trays_if_any = [&]() {
    if (trays->destroy_exited_trays()) {
      if (reconcile_closed_or_missing_panes(*trays, agent, services)) {
        invalidate_pending_handoffs_for_inactive_discussions(*trays, command_dispatcher, agent,
                                                             services, channels);
        reload_agent_overlay_if_open(agent, services);
      }
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
      redraw_active_surface(*trays, agent, services, browser_pane_view);
    }
  };

  while (stop_requested == 0) {
    process_pending_kills(*trays, agent);
    if (process_pending_pane_pastes(*trays, agent, clipboard, &services.discussion,
                                    parent_view_descriptor)) {
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
    }
    reconcile_exited_trays_if_any();
    if (process_pending_delayed_writes(*trays, agent, &services.discussion,
                                       parent_view_descriptor)) {
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
    }
    static_cast<void>(poll_pending_discussion_creates(*trays, command_dispatcher, agent, services,
                                                      channels, browser_pane_view));
    static_cast<void>(poll_pending_agent_launches(*trays, command_dispatcher, agent, services,
                                                  channels, browser_pane_view));
    if (!browser_pane_view && agent.preview_redraw_dirty && clipboard.overlay == nullptr &&
        services.ledger.overlay == nullptr && services.search_editor_overlay == nullptr &&
        services.search_history_overlay == nullptr) {
      maybe_redraw_agent_picker_preview(*trays, agent, /*force=*/false);
    }

    auto const steady_now = std::chrono::steady_clock::now();
    if ((steady_now - last_agent_process_poll_at) >= AGENT_PROCESS_POLL_INTERVAL) {
      last_agent_process_poll_at = steady_now;
      bool const worktrees_changed = refresh_known_worktrees_if_changed(services);
      bool const live_branches_changed =
          refresh_live_worktree_branches_if_changed(*trays, services);
      bool const labels_changed = (worktrees_changed || live_branches_changed) &&
                                  sync_agent_session_tray_labels(agent, services);
      if (worktrees_changed) {
        reload_ledger_overlay_if_open(services);
      }
      bool const any_process_changed =
          drain_agent_provider_events(*trays, agent, services, parent_view_descriptor);
      std::size_t const exited = agent.runtime.reconcile_exited_pane_processes(
          [&trays, &agent](std::string_view const tray_key, PaneId const pane_id) {
            if (has_pending_verified_launch_for_pane(agent, tray_key, pane_id)) {
              return true;
            }
            return trays->pane_has_foreground_process(tray_key, pane_id);
          },
          current_agent_timestamp());
      if (worktrees_changed || live_branches_changed || labels_changed || any_process_changed ||
          exited > 0U) {
        reload_agent_overlay_if_open(agent, services);
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
      }
    }

    if ((steady_now - last_clipboard_poll_at) >= CLIPBOARD_SYNC_POLL_INTERVAL) {
      last_clipboard_poll_at = steady_now;
      bool external_state_changed = false;
      if (clipboard.manager.reload_if_changed()) {
        if (std::optional<ClipboardEntry> const top = clipboard.manager.latest(); top.has_value()) {
          broadcast_clipboard_change(services, parent_view_descriptor, *top,
                                     {.source_label = "external", .sync_browser = true});
        }
        if (clipboard.overlay != nullptr) {
          ClipboardView const view = clipboard.overlay->view();
          clipboard.overlay->reload(view,
                                    build_clipboard_picker_rows(clipboard.manager, view,
                                                                current_clipboard_timestamp_ms()),
                                    std::nullopt, clipboard_preview_command(clipboard));
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
        external_state_changed = true;
      }
      if (services.ledger.manager.reload_if_changed()) {
        send_ledger_snapshot_event(parent_view_descriptor, services.ledger.manager);
        if (services.ledger.overlay != nullptr) {
          reload_ledger_overlay_if_open(services);
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
        external_state_changed = true;
      }
      if (external_state_changed) {
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      }
    }

    auto const host_resources_interval = host_cpu_baseline_pending
                                             ? HOST_RESOURCES_INITIAL_POLL_INTERVAL
                                             : HOST_RESOURCES_POLL_INTERVAL;
    if ((steady_now - last_host_resources_poll_at) >= host_resources_interval) {
      last_host_resources_poll_at = steady_now;
      HostResourcesStatus const previous_usage = services.host_resources.latest();
      HostResourcesStatus const current_usage = services.host_resources.sample();
      bool const cpu_just_became_available =
          host_cpu_baseline_pending && current_usage.cpu_percent.has_value();
      if (cpu_just_became_available) {
        host_cpu_baseline_pending = false;
      }
      if (cpu_just_became_available) {
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      } else if (current_usage != previous_usage) {
        send_host_resources_event(parent_view_descriptor, current_usage);
      }
    }

    AgentSessionTimestamp const loop_now = current_agent_timestamp();
    if (loop_now.milliseconds_since_epoch() -
            agent.last_maintenance_at.milliseconds_since_epoch() >=
        MAINTENANCE_INTERVAL_MS) {
      agent.last_maintenance_at = loop_now;
      static_cast<void>(cleanup_stale_prompt_files());
      std::size_t const maintained = agent.runtime.run_periodic_maintenance(loop_now);
      DiscussionTimestamp const disc_now(loop_now.milliseconds_since_epoch());
      DiscussionTimestamp const disc_cutoff(loop_now.milliseconds_since_epoch() -
                                            DISCUSSION_IDLE_EXPIRY_MS);
      std::size_t const expired_discussions = services.discussion.manager.archive_idle_discussions(
          DiscussionIdleExpiry{.cutoff = disc_cutoff, .archived_at = disc_now});
      if (expired_discussions > 0U) {
        invalidate_pending_handoffs_for_inactive_discussions(*trays, command_dispatcher, agent,
                                                             services, channels);
      }
      if (maintained > 0U || expired_discussions > 0U) {
        services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
        reload_agent_overlay_if_open(agent, services);
      }
      if (maintained > 0U || expired_discussions > 0U ||
          !agent.runtime.ordered_active_sessions().empty() ||
          !services.discussion.manager.active_discussions().empty()) {
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      }
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, services, last_size,
                                            parent_status_descriptor, browser_pane_view);

    if (services.file_search.open && !services.file_search.folder_override.has_value() &&
        services.file_search.last_tray_key != trays->active_id().key()) {
      trigger_file_search(*trays, services.file_search);
      publish_parent_status(*trays, command_dispatcher, agent, services, parent_status_descriptor);
    }

    std::vector<base::FileDescriptor> const agent_event_descriptors =
        agent.event_channel->poll_descriptors();
    std::vector<WorkspaceIpcPollEntry> const ipc_entries =
        services.ipc != nullptr ? services.ipc->poll_entries()
                                : std::vector<WorkspaceIpcPollEntry>{};
    base::FileDescriptor const file_search_notify_fd =
        services.file_search.runner.notification_descriptor();
    base::FileDescriptor const discussion_notify_fd =
        services.discussion.manager.notification_descriptor();
    std::optional<base::FileDescriptor> const agent_overlay_fd =
        agent.overlay != nullptr ? agent.overlay->process_file_descriptor() : std::nullopt;
    std::optional<base::FileDescriptor> const clipboard_overlay_fd =
        clipboard.overlay != nullptr ? clipboard.overlay->process_file_descriptor() : std::nullopt;
    std::optional<base::FileDescriptor> const ledger_overlay_fd =
        services.ledger.overlay != nullptr ? services.ledger.overlay->process_file_descriptor()
                                           : std::nullopt;
    std::optional<base::FileDescriptor> const search_editor_overlay_fd =
        services.search_editor_overlay != nullptr
            ? services.search_editor_overlay->process_file_descriptor()
            : std::nullopt;
    std::optional<base::FileDescriptor> const search_history_overlay_fd =
        services.search_history_overlay != nullptr
            ? services.search_history_overlay->process_file_descriptor()
            : std::nullopt;
    std::vector<base::FileDescriptor> tray_provision_fds;
    tray_provision_fds.reserve(services.pending_tray_provisions.size());
    for (PendingTrayProvision const& pending : services.pending_tray_provisions) {
      if (pending.process != nullptr) {
        if (std::optional<base::FileDescriptor> const fd = pending.process->file_descriptor();
            fd.has_value()) {
          tray_provision_fds.push_back(*fd);
        }
      }
    }
    std::vector<base::FileDescriptor> discussion_create_probe_fds;
    discussion_create_probe_fds.reserve(services.discussion.pending_creates.size());
    for (PendingDiscussionCreate const& pending : services.discussion.pending_creates) {
      if (std::optional<base::FileDescriptor> const fd = pending.probe.poll_descriptor();
          fd.has_value()) {
        discussion_create_probe_fds.push_back(*fd);
      }
    }
    std::vector<TrayOutputSource> const overlay_sources =
        trays->worktree_management_overlay_output_sources();
    std::vector<TrayPaneOutputSource> const output_sources = trays->output_sources();
    std::vector<pollfd> descriptors;
    descriptors.reserve(agent_event_descriptors.size() + ipc_entries.size() +
                        tray_provision_fds.size() + discussion_create_probe_fds.size() +
                        overlay_sources.size() + output_sources.size() + 9U);
    descriptors.push_back(readable_descriptor(PARENT_INPUT_DESCRIPTOR));
    std::optional<std::size_t> view_descriptor_index;
    if (parent_view_descriptor.has_value()) {
      view_descriptor_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*parent_view_descriptor));
    }
    std::size_t const file_search_notify_index = descriptors.size();
    descriptors.push_back(readable_descriptor(file_search_notify_fd));
    std::size_t const discussion_notify_index = descriptors.size();
    descriptors.push_back(readable_descriptor(discussion_notify_fd));
    std::size_t const agent_event_start = descriptors.size();
    for (base::FileDescriptor const fd : agent_event_descriptors) {
      descriptors.push_back(readable_descriptor(fd));
    }
    std::size_t const ipc_event_start = descriptors.size();
    for (WorkspaceIpcPollEntry const& entry : ipc_entries) {
      short const events = entry.want_write ? static_cast<short>(POLLIN | POLLOUT) : POLLIN;
      descriptors.push_back(pollfd{.fd = entry.descriptor.value(), .events = events, .revents = 0});
    }
    std::optional<std::size_t> agent_overlay_index;
    if (agent_overlay_fd.has_value()) {
      agent_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*agent_overlay_fd));
    }
    std::optional<std::size_t> clipboard_overlay_index;
    if (clipboard_overlay_fd.has_value()) {
      clipboard_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*clipboard_overlay_fd));
    }
    std::optional<std::size_t> ledger_overlay_index;
    if (ledger_overlay_fd.has_value()) {
      ledger_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*ledger_overlay_fd));
    }
    std::optional<std::size_t> search_editor_overlay_index;
    if (search_editor_overlay_fd.has_value()) {
      search_editor_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*search_editor_overlay_fd));
    }
    std::optional<std::size_t> search_history_overlay_index;
    if (search_history_overlay_fd.has_value()) {
      search_history_overlay_index = descriptors.size();
      descriptors.push_back(readable_descriptor(*search_history_overlay_fd));
    }
    std::size_t const tray_provision_start = descriptors.size();
    for (base::FileDescriptor const fd : tray_provision_fds) {
      descriptors.push_back(readable_descriptor(fd));
    }
    for (base::FileDescriptor const fd : discussion_create_probe_fds) {
      descriptors.push_back(readable_descriptor(fd));
    }
    std::size_t const overlay_descriptor_start = descriptors.size();
    for (TrayOutputSource const& source : overlay_sources) {
      descriptors.push_back(readable_descriptor(source.file_descriptor));
    }
    std::size_t const tray_descriptor_start = descriptors.size();
    for (TrayPaneOutputSource const& source : output_sources) {
      descriptors.push_back(readable_descriptor(source.file_descriptor));
    }

    int poll_timeout = POLL_TIMEOUT_MILLISECONDS;
    if (!agent.pending_pane_pastes.empty()) {
      poll_timeout = 10;
    } else if (!agent.pending_delayed_writes.empty() || !agent.pending_launches.empty() ||
               !services.discussion.pending_creates.empty()) {
      poll_timeout = 20;
    } else if (agent.preview_redraw_dirty && agent.overlay != nullptr) {
      poll_timeout = 50;
    }
    int const result =
        poll(descriptors.data(), static_cast<nfds_t>(descriptors.size()), poll_timeout);
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw std::runtime_error(std::string("poll workspace parent failed: ") +
                               std::strerror(errno));
    }
    if (result == 0) {
      if (services.search_editor_overlay != nullptr &&
          services.search_editor_overlay->refresh_process_state() &&
          services.search_editor_overlay->finished()) {
        finish_search_editor_overlay(*trays, command_dispatcher, agent, services, channels,
                                     browser_pane_view);
      }
      reconcile_exited_trays_if_any();
      static_cast<void>(poll_pending_tray_provisions(*trays, command_dispatcher, agent, services,
                                                     {}, {}, channels, browser_pane_view));
      static_cast<void>(poll_pending_discussion_creates(*trays, command_dispatcher, agent, services,
                                                        channels, browser_pane_view));
      static_cast<void>(poll_pending_agent_launches(*trays, command_dispatcher, agent, services,
                                                    channels, browser_pane_view));
      continue;
    }

    synchronize_active_tray_size_if_changed(*trays, command_dispatcher, agent, services, last_size,
                                            parent_status_descriptor, browser_pane_view);

    if ((descriptors[file_search_notify_index].revents & POLLIN) != 0) {
      if (std::optional<FileSearchResponse> resp =
              services.file_search.runner.take_completed_response();
          resp.has_value() && resp->search_id == services.file_search.latest_search_id) {
        services.file_search.searching = false;
        services.file_search.error = resp->error;
        send_file_search_results_event(parent_view_descriptor, *resp);
        services.file_search.last_response = std::move(*resp);
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
      }
    }

    if ((descriptors[discussion_notify_index].revents & POLLIN) != 0) {
      static_cast<void>(poll_completed_discussion_turns(*trays, command_dispatcher, agent, services,
                                                        channels, browser_pane_view));
    }

    // Drain any incoming provider hook events from the Unix domain socket.
    bool agent_event_ready = false;
    for (std::size_t index = 0U; index < agent_event_descriptors.size(); ++index) {
      if ((descriptors[agent_event_start + index].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        agent_event_ready = true;
        break;
      }
    }
    if (agent_event_ready) {
      std::vector<DiscussionId> autopilot_candidates;
      bool event_changed = drain_agent_provider_events(
          *trays, agent, services, parent_view_descriptor, &autopilot_candidates);
      for (DiscussionId const& cand : autopilot_candidates) {
        if (maybe_run_autopilot_step(*trays, command_dispatcher, agent, services, cand, channels,
                                     browser_pane_view)) {
          event_changed = true;
        }
      }
      if (event_changed) {
        reload_agent_overlay_if_open(agent, services);
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
      }
    }

    bool ipc_ready = false;
    bool ipc_writable = false;
    for (std::size_t index = 0U; index < ipc_entries.size(); ++index) {
      short const revents = descriptors[ipc_event_start + index].revents;
      if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        ipc_ready = true;
      }
      if ((revents & POLLOUT) != 0) {
        ipc_writable = true;
      }
    }
    process_workspace_ipc_events(*trays, command_dispatcher, agent, services, last_size, channels,
                                 browser_pane_view, ipc_ready, ipc_writable);

    if (view_descriptor_index.has_value() &&
        (descriptors[*view_descriptor_index].revents & POLLIN) != 0) {
      if (!parent_view_descriptor.has_value()) {
        throw std::logic_error("pane view poll index has no descriptor");
      }
      if (read_pane_view_input(*trays, command_dispatcher, agent, services,
                               parent_view_descriptor.value(), parent_view_buffer, last_size,
                               parent_status_descriptor)) {
        continue;
      }
    }

    if ((descriptors[0].revents & POLLIN) != 0) {
      if (forward_parent_input_to_active_tray(*trays, input_decoder, command_dispatcher, agent,
                                              services, last_size, parent_status_descriptor,
                                              browser_pane_view)) {
        continue;
      }
    }

    if (search_editor_overlay_index.has_value() && search_editor_overlay_fd.has_value() &&
        poll_search_editor_overlay(*trays, command_dispatcher, agent, services,
                                   descriptors[*search_editor_overlay_index],
                                   *search_editor_overlay_fd, channels, browser_pane_view)) {
      continue;
    }

    if (search_history_overlay_index.has_value() && search_history_overlay_fd.has_value() &&
        poll_search_history_overlay(*trays, command_dispatcher, agent, services,
                                    descriptors[*search_history_overlay_index],
                                    *search_history_overlay_fd, channels, browser_pane_view)) {
      continue;
    }

    if (!tray_provision_fds.empty() &&
        poll_pending_tray_provisions(
            *trays, command_dispatcher, agent, services,
            std::span<pollfd const>(descriptors.data() + tray_provision_start,
                                    tray_provision_fds.size()),
            tray_provision_fds, channels, browser_pane_view)) {
      continue;
    }

    if (clipboard_overlay_index.has_value() && clipboard_overlay_fd.has_value() &&
        poll_clipboard_overlay(*trays, command_dispatcher, agent, services,
                               descriptors[*clipboard_overlay_index], *clipboard_overlay_fd,
                               channels, browser_pane_view)) {
      continue;
    }

    if (ledger_overlay_index.has_value() && ledger_overlay_fd.has_value() &&
        poll_ledger_overlay(*trays, command_dispatcher, agent, services,
                            descriptors[*ledger_overlay_index], *ledger_overlay_fd, channels,
                            browser_pane_view)) {
      continue;
    }

    if (agent_overlay_index.has_value() && agent_overlay_fd.has_value() &&
        poll_agent_overlay(*trays, command_dispatcher, agent, services,
                           descriptors[*agent_overlay_index], *agent_overlay_fd, channels,
                           browser_pane_view)) {
      continue;
    }

    poll_worktree_overlays(*trays, command_dispatcher, agent, services, overlay_sources,
                           std::span<pollfd const>(descriptors.data() + overlay_descriptor_start,
                                                   overlay_sources.size()),
                           channels, browser_pane_view);

    std::vector<std::pair<std::string, PaneId>> panes_returned_to_prompt;
    std::vector<AgentSessionId> osc_completed_sessions;
    bool any_pane_agent_state_changed = false;
    for (std::size_t index = 0; index < output_sources.size(); ++index) {
      pollfd const& descriptor = descriptors[tray_descriptor_start + index];
      if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        TrayOutputDrawResult draw_result = draw_tray_output(
            *trays, agent, services, output_sources[index], parent_view_descriptor);
        if (draw_result.returned_to_prompt) {
          panes_returned_to_prompt.emplace_back(output_sources[index].tray_id.key(),
                                                output_sources[index].pane_id);
        }
        if (draw_result.completed_turn_session_id.has_value()) {
          osc_completed_sessions.push_back(std::move(*draw_result.completed_turn_session_id));
        }
        any_pane_agent_state_changed =
            any_pane_agent_state_changed || draw_result.agent_state_changed;
      }
    }
    if (!panes_returned_to_prompt.empty() || any_pane_agent_state_changed ||
        !osc_completed_sessions.empty()) {
      // Drain any hook events emitted right before the foreground process exited so clean
      // Stop/SessionEnd completions take precedence over unexpected-exit reconciliation.
      bool any_changed = any_pane_agent_state_changed;
      std::vector<DiscussionId> autopilot_candidates;
      if (!panes_returned_to_prompt.empty()) {
        any_changed = drain_agent_provider_events(*trays, agent, services, parent_view_descriptor,
                                                  &autopilot_candidates) ||
                      any_changed;
        AgentSessionTimestamp const reconcile_now = current_agent_timestamp();
        for (auto const& [tray_key, pane_id] : panes_returned_to_prompt) {
          if (has_pending_verified_launch_for_pane(agent, tray_key, pane_id)) {
            continue;
          }
          retire_confirmed_verified_launch_for_pane(*trays, agent, tray_key, pane_id);
          any_changed =
              agent.runtime.reconcile_pane_returned_to_prompt(tray_key, pane_id, reconcile_now) ||
              any_changed;
        }
      }
      if (!osc_completed_sessions.empty()) {
        DiscussionTimestamp const osc_now = current_discussion_timestamp();
        for (AgentSessionId const& completed_id : osc_completed_sessions) {
          if (std::optional<DiscussionId> const updated_disc =
                  services.discussion.manager.handle_implementer_stop_hook(completed_id, osc_now);
              updated_disc.has_value()) {
            services.discussion.queue.sync_from_sources(agent.runtime, services.discussion.manager);
            if (services.discussion.manager.open_discussion_id() == updated_disc) {
              if (Discussion const* const detail = services.discussion.manager.find(*updated_disc);
                  detail != nullptr) {
                send_discussion_detail_event(
                    parent_view_descriptor, *detail, services.discussion.queue, agent.runtime,
                    services.discussion.manager.live_progress(*updated_disc));
              }
            }
            any_changed = true;
          }
          if (std::optional<DiscussionId> const bound_disc =
                  services.discussion.manager.find_discussion_by_bound_implementer(completed_id);
              bound_disc.has_value() &&
              std::ranges::find(autopilot_candidates, *bound_disc) == autopilot_candidates.end()) {
            autopilot_candidates.push_back(*bound_disc);
          }
        }
      }
      for (DiscussionId const& cand : autopilot_candidates) {
        if (maybe_run_autopilot_step(*trays, command_dispatcher, agent, services, cand, channels,
                                     browser_pane_view)) {
          any_changed = true;
        }
      }
      if (any_changed) {
        reload_agent_overlay_if_open(agent, services);
        publish_parent_status(*trays, command_dispatcher, agent, services,
                              parent_status_descriptor);
        if (agent.overlay != nullptr) {
          redraw_active_surface(*trays, agent, services, browser_pane_view);
        }
      }
    }
    reconcile_exited_trays_if_any();
    static_cast<void>(poll_pending_discussion_creates(*trays, command_dispatcher, agent, services,
                                                      channels, browser_pane_view));
    static_cast<void>(poll_pending_agent_launches(*trays, command_dispatcher, agent, services,
                                                  channels, browser_pane_view));
  }

  cancel_pending_agent_launches(agent);
  cancel_pending_discussion_creates(services);
  services.discussion.manager.shutdown();
  return 0;
}

int run_workspace_parent_command(std::span<char*> const arguments) {
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--forward-agent-hook-event") {
    return run_agent_provider_event_forwarder();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--register-worktree-repository") {
    return run_worktree_repository_registration_command(
        arguments, {.standard_output = std::cout, .error_output = std::cerr});
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--provision-worktree") {
    return run_worktree_provision_command(
        arguments, {.standard_output = std::cout, .error_output = std::cerr});
  }
  if (arguments.size() == 4 && std::string_view(arguments[1]) == "--clipboard-preview") {
    return run_clipboard_preview_command(arguments[2], arguments[3]);
  }
  if (arguments.size() == 4 && std::string_view(arguments[1]) == "--ledger-preview") {
    return run_ledger_preview_command(arguments[2], arguments[3]);
  }
  if (arguments.size() == 4 && std::string_view(arguments[1]) == "--selection-search-preview") {
    std::string_view const index_arg(arguments[3]);
    std::size_t index = 0U;
    std::from_chars_result const parsed =
        std::from_chars(index_arg.data(), index_arg.data() + index_arg.size(), index);
    if (parsed.ec != std::errc{} || parsed.ptr != index_arg.data() + index_arg.size()) {
      return 0;
    }
    SelectionSearchHistory const history =
        SelectionSearchHistory::load_or_recover(std::filesystem::path(arguments[2]));
    if (std::optional<std::string> const entry = history.entry_at(index); entry.has_value()) {
      std::cout << *entry << '\n';
    }
    return 0;
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--clipboard-copy") {
    return run_clipboard_copy_command();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--clipboard-paste") {
    return run_clipboard_paste_command();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--editor-bridge") {
    return run_editor_bridge_command();
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--exec-agent") {
    return run_exec_agent_command(arguments);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--verified-launch") {
    return run_verified_launch_command(arguments);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--ledger") {
    return run_ledger_cli_command(arguments);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--spawn-tray") {
    return run_spawn_tray_cli_command(arguments);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--list-trays") {
    return run_list_trays_cli_command(arguments);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--review-reply") {
    return run_review_reply_cli_command(arguments);
  }
  if (arguments.size() >= 2 && std::string_view(arguments[1]) == "--moe") {
    return run_moe_cli_command(arguments);
  }
  if (arguments.size() != 1) {
    std::cerr << "usage: workspace_parent\n";
    return 2;
  }
  return run_workspace_parent();
}

int exec_configured_login_shell() {
  if (!configure_terminal_environment()) {
    return 126;
  }

  std::vector<std::string> const command = interactive_shell_command(configured_login_shell());

  std::vector<char*> argv;
  argv.reserve(command.size() + 1);
  for (std::string const& part : command) {
    argv.push_back(const_cast<char*>(part.c_str()));
  }
  argv.push_back(nullptr);

  execvp(argv[0], argv.data());
  std::cerr << "workspace_parent: failed to exec " << command.front() << ": "
            << std::strerror(errno) << '\n';
  return 127;
}

}  // namespace moe::parent
