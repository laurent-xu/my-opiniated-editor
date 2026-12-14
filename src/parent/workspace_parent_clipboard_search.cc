#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/clipboard/clipboard_manager.h"
#include "src/parent/clipboard/clipboard_overlay.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/overlay/path_picker_overlay.h"
#include "src/parent/overlay/text_editor_overlay.h"
#include "src/parent/pane/pane_geometry.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/search/file_search_runner.h"
#include "src/parent/shell/shell_configuration.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/workspace_parent_wire.h"

namespace moe::parent {

using base::TerminalSize;

namespace {

std::string selection_search_preview_command(WorkspaceServices const& services) {
  return shell_quote_single(services.clipboard.parent_executable.string()) +
         " --selection-search-preview " +
         shell_quote_single(services.search_history.store_path().string()) + " {1}";
}

std::vector<std::filesystem::path> build_selection_search_history_rows(
    std::vector<std::string> const& queries) {
  std::vector<std::filesystem::path> rows;
  rows.reserve(queries.size());
  for (std::size_t index = 0U; index < queries.size(); ++index) {
    std::string display;
    display.reserve(std::min<std::size_t>(queries[index].size(), 160U));
    for (char const c : queries[index]) {
      if (c == '\n') {
        display.append(" / ");
      } else if (c == '\t') {
        display.push_back(' ');
      } else if (static_cast<unsigned char>(c) >= 0x20U) {
        display.push_back(c);
      }
      if (display.size() >= 140U) {
        display.append("...");
        break;
      }
    }
    rows.emplace_back(std::to_string(index) + "\t" + display);
  }
  return rows;
}

void write_bracketed_paste_to_overlay(TextEditorOverlay& overlay, std::string_view const text) {
  if (!overlay.bracketed_paste_enabled()) {
    overlay.write_input(text);
    return;
  }
  constexpr std::string_view END_SEQUENCE = "\x1b[201~";
  std::string payload("\x1b[200~");
  payload.reserve(text.size() + 12U);
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t const found = text.find(END_SEQUENCE, pos);
    if (found == std::string_view::npos) {
      payload.append(text.substr(pos));
      break;
    }
    payload.append(text.substr(pos, found - pos));
    pos = found + END_SEQUENCE.size();
  }
  payload.append(END_SEQUENCE);
  overlay.write_input(payload);
}

}  // namespace

std::string clipboard_preview_command(ClipboardContext const& clipboard) {
  return shell_quote_single(clipboard.parent_executable.string()) + " --clipboard-preview " +
         shell_quote_single(clipboard.manager.store_directory().string()) + " {1}";
}

std::filesystem::path effective_file_search_root(TrayManager const& trays,
                                                 FileSearchContext const& fs) {
  if (fs.folder_override.has_value() && !fs.folder_override->empty()) {
    return *fs.folder_override;
  }
  return trays.active_snapshot().working_directory;
}

void trigger_file_search(TrayManager const& trays, FileSearchContext& fs) {
  std::uint64_t const id = fs.next_search_id++;
  fs.latest_search_id = id;
  fs.searching = true;
  fs.error.reset();
  fs.last_tray_key = trays.active_id().key();
  fs.runner.start_search(FileSearchRequest{
      .search_id = id,
      .root_directory = effective_file_search_root(trays, fs),
      .file_query = fs.file_query,
      .file_regex = fs.file_regex,
      .content_query = fs.content_query,
      .content_regex = fs.content_regex,
      .rg_executable = configured_rg_executable(),
  });
}

ClipboardSource parse_clipboard_source(std::string_view const source) {
  if (source == "editor") {
    return ClipboardSource::EDITOR;
  }
  if (source == "client") {
    return ClipboardSource::CLIENT_EXTENSION;
  }
  if (source == "fileSearch") {
    return ClipboardSource::FILE_SEARCH;
  }
  if (source == "promote") {
    return ClipboardSource::PROMOTE;
  }
  return ClipboardSource::PANE_SELECTION;
}

bool handle_clipboard_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     std::string_view const payload, TerminalSize const size,
                                     ParentChannels const channels) {
  std::optional<BrowserClipboardActionPayload> const parsed =
      parse_browser_clipboard_action(payload);
  if (!parsed.has_value()) {
    return false;
  }
  BrowserClipboardActionPayload const& action = *parsed;

  ClipboardContext& clipboard = services.clipboard;
  std::string_view const kind = action.action;
  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;
  std::int64_t const now_ms = current_clipboard_timestamp_ms();

  if (kind == "togglePicker") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (clipboard.overlay != nullptr) {
      clipboard.overlay.reset();
    } else {
      agent.overlay.reset();
      services.ledger.overlay.reset();
      trays.clear_active_worktree_management_overlay();
      clipboard.manager.reload_if_changed();
      clipboard.manager.clear_notice();
      clipboard.overlay = ClipboardOverlay::start(
          clipboard.fzf_executable, ClipboardView::ALL,
          build_clipboard_picker_rows(clipboard.manager, ClipboardView::ALL, now_ms), size,
          std::nullopt, clipboard_preview_command(clipboard));
    }
    publish = true;
    redraw = true;
    sources_invalidated = true;
  } else if (kind == "copy" || kind == "syncFromClient") {
    std::string copy_text = action.text;
    ClipboardSource source = kind == "syncFromClient" ? ClipboardSource::CLIENT_EXTENSION
                                                      : parse_clipboard_source(action.source);
    if (kind == "copy" && copy_text.empty() && services.ipc != nullptr) {
      if (std::optional<EditorVisualSelection> const sel = services.ipc->request_visual_selection(
              trays.active_id().key(), trays.active_focused_pane_id());
          sel.has_value() && !sel->text.empty()) {
        copy_text = sel->text;
        source = ClipboardSource::EDITOR;
      }
    }
    ClipboardPushResult const pushed = clipboard.manager.push(copy_text, source, now_ms);
    if (pushed.accepted && pushed.entry.has_value()) {
      if (kind == "copy") {
        clipboard.manager.set_notice("Copied " +
                                     format_clipboard_byte_size(pushed.entry->metadata.byte_size));
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
                                   {.source_label = "editor", .sync_browser = true});
      } else {
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
                                   {.source_label = "client", .sync_browser = false});
      }
      if (clipboard.overlay != nullptr && pushed.changed) {
        ClipboardView const view = clipboard.overlay->view();
        clipboard.overlay->reload(view,
                                  build_clipboard_picker_rows(clipboard.manager, view, now_ms),
                                  std::nullopt, clipboard_preview_command(clipboard));
        redraw = true;
        sources_invalidated = true;
      }
      publish = true;
    } else if (pushed.error.has_value()) {
      publish = true;
    }
  } else if (kind == "paste") {
    clipboard.manager.reload_if_changed();
    std::optional<ClipboardEntry> const top = clipboard.manager.latest();
    if (top.has_value()) {
      if (services.search_editor_overlay != nullptr) {
        write_bracketed_paste_to_overlay(*services.search_editor_overlay, top->text);
        clipboard.manager.clear_notice();
      } else {
        std::string const tray_key = trays.active_id().key();
        PaneId const pane_id = trays.active_focused_pane_id();
        if (enqueue_pane_paste(
                trays, agent, clipboard,
                PanePasteRequest{.tray_key = tray_key, .pane_id = pane_id, .text = top->text})) {
          clipboard.manager.clear_notice();
          if (trays.pane_has_foreground_process(tray_key, pane_id)) {
            agent.runtime.record_pane_activity(tray_key, pane_id, current_agent_timestamp());
          }
        } else {
          publish = true;
        }
      }
    } else {
      clipboard.manager.set_notice("Clipboard is empty");
      publish = true;
    }
  } else if (kind == "pasteToSelectionSearch") {
    clipboard.manager.reload_if_changed();
    std::optional<ClipboardEntry> const top = clipboard.manager.latest();
    if (top.has_value()) {
      send_selection_search_paste_event(channels.view, top->text);
    } else {
      clipboard.manager.set_notice("Clipboard is empty");
      publish = true;
    }
  } else if (kind == "editSelectionSearch") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    clipboard.overlay.reset();
    services.ledger.overlay.reset();
    agent.overlay.reset();
    trays.clear_active_worktree_management_overlay();
    services.search_history_overlay.reset();
    services.search_history_overlay_queries.clear();
    services.search_editor_overlay.reset();
    try {
      services.search_editor_overlay =
          TextEditorOverlay::start(configured_editor_executable(), action.text,
                                   trays.active_snapshot().working_directory, size);
      write_all(PARENT_OUTPUT_DESCRIPTOR, CLEAR_TERMINAL_SURFACE);
      publish = true;
      sources_invalidated = true;
    } catch (std::exception const& error) {
      clipboard.manager.set_notice(std::string("Unable to open search editor: ") + error.what());
      publish = true;
    }
  } else if (kind == "recordSelectionSearch") {
    if (services.search_history.record(action.text)) {
      send_selection_search_history_event(channels.view, services.search_history.entries());
    }
  } else if (kind == "requestSelectionSearchHistory") {
    static_cast<void>(services.search_history.reload_if_changed());
    send_selection_search_history_event(channels.view, services.search_history.entries());
  } else if (kind == "openSelectionSearchHistory") {
    static_cast<void>(services.search_history.reload_if_changed());
    if (services.search_history.entries().empty()) {
      clipboard.manager.set_notice("Search history is empty");
      publish = true;
    } else {
      agent.runtime.cancel_archive_confirmation();
      dispatcher.cancel_pending_pane_close();
      clipboard.overlay.reset();
      services.ledger.overlay.reset();
      agent.overlay.reset();
      trays.clear_active_worktree_management_overlay();
      services.search_editor_overlay.reset();
      services.search_history_overlay_queries = services.search_history.entries();
      services.search_history_overlay = PathPickerOverlay::start(
          clipboard.fzf_executable,
          build_selection_search_history_rows(services.search_history_overlay_queries),
          "Search History> ", size, 0U, selection_search_preview_command(services),
          /*tab_delimited_id_column=*/true);
      publish = true;
      redraw = true;
      sources_invalidated = true;
    }
  } else if (kind == "promote") {
    std::optional<ClipboardEntryId> target_id;
    if (!action.entry_id.empty()) {
      target_id = ClipboardEntryId(action.entry_id);
    } else if (clipboard.overlay != nullptr) {
      target_id = clipboard.overlay->highlighted_entry_id();
    }
    if (target_id.has_value()) {
      if (std::optional<ClipboardEntry> const promoted =
              clipboard.manager.promote(*target_id, now_ms);
          promoted.has_value()) {
        clipboard.manager.set_notice(
            "Promoted to top (" + format_clipboard_byte_size(promoted->metadata.byte_size) + ")");
        broadcast_clipboard_change(services, channels.view, *promoted,
                                   {.source_label = "promote", .sync_browser = true});
        if (clipboard.overlay != nullptr) {
          clipboard.overlay.reset();
          redraw = true;
          sources_invalidated = true;
        }
        publish = true;
      }
    }
  } else if (kind == "quoteToAgent") {
    std::optional<AgentProvider> const provider = parse_agent_provider_wire_name(action.provider);
    std::optional<ClipboardEntryId> target_id;
    if (!action.entry_id.empty()) {
      target_id = ClipboardEntryId(action.entry_id);
    } else if (clipboard.overlay != nullptr) {
      target_id = clipboard.overlay->highlighted_entry_id();
    }
    if (provider.has_value() && target_id.has_value()) {
      if (std::optional<ClipboardEntry> const item = clipboard.manager.entry(*target_id);
          item.has_value()) {
        clipboard.overlay.reset();
        QuotedPromptContext quoted{
            .text = item->text,
            .source_label =
                "Clipboard (" + format_clipboard_byte_size(item->metadata.byte_size) + ")",
            .language = {},
        };
        if (action.pick_tray) {
          static_cast<void>(open_tray_selector_for_agent(trays, dispatcher, agent, services,
                                                         *provider, std::move(quoted), size));
        } else {
          send_open_prompt_composer_event(channels.view, *provider, trays.active_id(), services,
                                          quoted);
        }
        publish = true;
        redraw = true;
        sources_invalidated = true;
      }
    }
  } else if (kind == "quoteToExisting") {
    std::optional<ClipboardEntryId> target_id;
    if (!action.entry_id.empty()) {
      target_id = ClipboardEntryId(action.entry_id);
    } else if (clipboard.overlay != nullptr) {
      target_id = clipboard.overlay->highlighted_entry_id();
    }
    if (target_id.has_value()) {
      if (std::optional<ClipboardEntry> const item = clipboard.manager.entry(*target_id);
          item.has_value()) {
        QuotedPromptContext quoted{
            .text = item->text,
            .source_label =
                "Clipboard (" + format_clipboard_byte_size(item->metadata.byte_size) + ")",
            .language = {},
        };
        open_agent_picker_for_quote(trays, dispatcher, agent, services, std::move(quoted), size);
        publish = true;
        redraw = true;
        sources_invalidated = true;
      }
    }
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

bool handle_file_search_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                       AgentContext& agent, WorkspaceServices& services,
                                       std::string_view const payload,
                                       ParentChannels const channels) {
  std::optional<BrowserFileSearchActionPayload> const parsed =
      parse_browser_file_search_action(payload);
  if (!parsed.has_value()) {
    return false;
  }
  BrowserFileSearchActionPayload const& action = *parsed;

  ClipboardContext& clipboard = services.clipboard;
  FileSearchContext& fs = services.file_search;
  std::string_view const kind = action.action;
  bool publish = false;
  bool redraw = false;
  bool sources_invalidated = false;

  if (kind == "toggle") {
    fs.open = !fs.open;
    fs.notice.reset();
    if (fs.open) {
      trigger_file_search(trays, fs);
    } else {
      fs.runner.cancel();
      fs.searching = false;
    }
    publish = true;
  } else if (kind == "query") {
    fs.notice.reset();
    std::filesystem::path const tray_root = trays.active_snapshot().working_directory;
    if (!action.folder.empty()) {
      std::filesystem::path const expanded = expand_search_folder(action.folder, tray_root);
      if (expanded == tray_root) {
        fs.folder_override.reset();
      } else {
        fs.folder_override = expanded;
      }
    } else {
      fs.folder_override.reset();
    }
    fs.file_query = action.file_query;
    fs.file_regex = action.file_regex;
    fs.content_query = action.content_query;
    fs.content_regex = action.content_regex;
    trigger_file_search(trays, fs);
    publish = true;
  } else if (kind == "resetFolder") {
    fs.folder_override.reset();
    fs.notice.reset();
    trigger_file_search(trays, fs);
    publish = true;
  } else if (kind == "copySelectedPath") {
    if (!action.path.empty()) {
      std::string copy_path = action.path;
      if (fs.folder_override.has_value()) {
        std::filesystem::path candidate(copy_path);
        if (candidate.is_relative()) {
          copy_path =
              (effective_file_search_root(trays, fs) / candidate).lexically_normal().string();
        }
      }
      ClipboardPushResult const pushed = clipboard.manager.push(
          copy_path, ClipboardSource::FILE_SEARCH, current_clipboard_timestamp_ms());
      if (pushed.accepted && pushed.entry.has_value()) {
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
                                   {.source_label = "fileSearch", .sync_browser = true});
        fs.notice = "Copied path";
      }
      publish = true;
    }
  } else if (kind == "copyAllPaths") {
    if (fs.file_query.empty() && fs.content_query.empty()) {
      fs.notice = "Enter a file or content filter before copying all paths";
      publish = true;
    } else if (!fs.last_response.has_value() || fs.last_response->all_matched_paths.empty()) {
      fs.notice = "No matching files to copy";
      publish = true;
    } else {
      std::size_t const total_paths = fs.last_response->all_matched_paths.size();
      std::size_t const count = std::min(total_paths, MAX_COPY_ALL_FILE_PATHS);
      std::filesystem::path const resp_root(fs.last_response->root_directory);
      bool const copy_absolute = fs.folder_override.has_value() && !resp_root.empty();
      std::string joined;
      for (std::size_t index = 0U; index < count; ++index) {
        if (index > 0U) {
          joined.push_back('\n');
        }
        std::string const& rel = fs.last_response->all_matched_paths[index];
        if (copy_absolute) {
          joined.append((resp_root / rel).lexically_normal().string());
        } else {
          joined.append(rel);
        }
      }
      ClipboardPushResult const pushed = clipboard.manager.push(
          joined, ClipboardSource::FILE_SEARCH, current_clipboard_timestamp_ms());
      if (pushed.accepted && pushed.entry.has_value()) {
        broadcast_clipboard_change(services, channels.view, *pushed.entry,
                                   {.source_label = "fileSearch", .sync_browser = true});
        if (total_paths > MAX_COPY_ALL_FILE_PATHS) {
          fs.notice = "Copied first " + std::to_string(MAX_COPY_ALL_FILE_PATHS) + " of " +
                      std::to_string(total_paths) + " matching paths (capped)";
        } else {
          fs.notice = "Copied " + std::to_string(count) + " file path" + (count == 1U ? "" : "s");
        }
      }
      publish = true;
    }
  } else if (kind == "previewFile") {
    if (!action.path.empty()) {
      std::filesystem::path target_path(action.path);
      if (target_path.is_relative()) {
        target_path = (effective_file_search_root(trays, fs) / target_path).lexically_normal();
      }
      FilePreviewResponse const preview = read_file_preview(FilePreviewRequest{
          .file_path = target_path,
          .target_line = action.line,
          .context_lines = 40,
      });
      send_file_search_preview_event(channels.view, action.search_id, preview);
    }
  } else if (kind == "openFile") {
    if (!action.path.empty()) {
      fs.notice.reset();
      std::filesystem::path target_path(action.path);
      if (target_path.is_relative()) {
        target_path = (effective_file_search_root(trays, fs) / target_path).lexically_normal();
      }
      std::optional<int> const line =
          action.line > 0 ? std::optional<int>(action.line) : std::nullopt;
      std::string const active_tray_key = trays.active_id().key();
      PaneId const focused_pane = trays.active_focused_pane_id();

      bool opened_in_tab = false;
      bool editor_timed_out = false;
      std::optional<std::string> editor_error;
      if (!action.force_new_pane && services.ipc != nullptr) {
        std::vector<PaneId> candidate_panes;
        if (services.ipc->has_editor_in_pane(active_tray_key, focused_pane)) {
          candidate_panes.push_back(focused_pane);
        }
        for (PaneId const candidate : services.ipc->editor_panes_in_tray(active_tray_key)) {
          if (candidate != focused_pane && trays.has_pane(active_tray_key, candidate)) {
            candidate_panes.push_back(candidate);
          }
        }
        for (PaneId const editor_pane : candidate_panes) {
          EditorOpenTabResult const tab_result = services.ipc->request_open_tab(
              active_tray_key, editor_pane, target_path.string(), line);
          if (tab_result.ok) {
            if (editor_pane != focused_pane) {
              static_cast<void>(trays.focus_active_pane(editor_pane));
              redraw = true;
            }
            opened_in_tab = true;
            publish = true;
            break;
          }
          if (tab_result.timed_out) {
            editor_timed_out = true;
          } else if (!editor_error.has_value()) {
            editor_error = tab_result.error;
          }
        }
        if (!opened_in_tab && editor_error.has_value()) {
          fs.notice = "Editor tab failed: " + *editor_error;
          publish = true;
          opened_in_tab = true;
        }
      }

      if (!opened_in_tab) {
        PaneId target_pane = focused_pane;
        bool const must_split = action.force_new_pane ||
                                (trays.pane_prompt_generation(active_tray_key, target_pane) > 0U &&
                                 trays.pane_has_foreground_process(active_tray_key, target_pane));
        std::vector<std::string> cmd = editor_open_file_command(
            configured_editor_executable(), target_path, line, services.editor_scripts);
        std::optional<std::string> const editor_notice =
            editor_timed_out
                ? std::optional<std::string>("Existing editor unresponsive; opened in new pane")
                : std::nullopt;
        if (must_split) {
          PaneSplitAxis const axis = auto_split_axis_for_pane(trays, active_tray_key, target_pane);
          target_pane = trays.split_active_focused_pane(axis, PaneInsertion::AFTER);
          sources_invalidated = true;
          redraw = true;
        }
        if (!trays.pane_is_prompt_ready(active_tray_key, target_pane)) {
          enqueue_pending_editor_command(agent, active_tray_key, target_pane, std::move(cmd),
                                         editor_notice);
        } else if (!trays.launch_command_in_pane(active_tray_key, target_pane, cmd)) {
          fs.notice = "Pane is busy or shell prompt is not ready";
        } else if (editor_notice.has_value()) {
          fs.notice = *editor_notice;
        }
        publish = true;
      }
    }
  }

  if (publish) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

}  // namespace moe::parent
