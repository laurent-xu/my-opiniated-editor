#include "src/parent/workspace_parent_wire.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/parent/agent/provider_event_wire.pb.h"
#include "src/parent/clipboard/clipboard_wire.pb.h"
#include "src/parent/ledger/ledger_wire.pb.h"
#include "src/parent/search/file_search_wire.pb.h"
#include "src/parent/view/ui_event_wire.pb.h"

namespace moe::parent {
namespace {

google::protobuf::json::ParseOptions browser_action_parse_options() {
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  return options;
}

std::optional<std::string> serialize_ui_proto(google::protobuf::Message const& message) {
  google::protobuf::json::PrintOptions options;
  options.always_print_fields_with_no_presence = true;
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(message, &json, options).ok()) {
    return std::nullopt;
  }
  return json;
}

}  // namespace

std::optional<BrowserClipboardActionPayload> parse_browser_clipboard_action(
    std::string_view const payload) {
  clipboard_wire::BrowserClipboardAction proto;
  if (!google::protobuf::json::JsonStringToMessage(payload, &proto, browser_action_parse_options())
           .ok()) {
    return std::nullopt;
  }
  return BrowserClipboardActionPayload{
      .action = proto.action(),
      .text = proto.text(),
      .entry_id = proto.entry_id(),
      .source = proto.source(),
      .provider = proto.provider(),
      .pick_tray = proto.pick_tray(),
  };
}

std::optional<BrowserFileSearchActionPayload> parse_browser_file_search_action(
    std::string_view const payload) {
  search_wire::BrowserFileSearchAction proto;
  if (!google::protobuf::json::JsonStringToMessage(payload, &proto, browser_action_parse_options())
           .ok()) {
    return std::nullopt;
  }
  return BrowserFileSearchActionPayload{
      .action = proto.action(),
      .folder = proto.folder(),
      .file_query = proto.file_query(),
      .file_regex = proto.file_regex(),
      .content_query = proto.content_query(),
      .content_regex = proto.content_regex(),
      .path = proto.path(),
      .line = proto.line(),
      .force_new_pane = proto.force_new_pane(),
      .search_id = proto.search_id(),
  };
}

std::optional<BrowserAgentActionPayload> parse_browser_agent_action(
    std::string_view const payload) {
  agent_wire::BrowserAgentAction proto;
  if (!google::protobuf::json::JsonStringToMessage(payload, &proto, browser_action_parse_options())
           .ok()) {
    return std::nullopt;
  }
  BrowserAgentActionPayload action{
      .action = proto.action(),
      .provider = proto.provider(),
      .session_id = proto.session_id(),
      .direction = proto.direction(),
      .confirmed = proto.confirmed(),
      .visible = proto.visible(),
      .tray_key = proto.tray_key(),
      .panes = {},
      .pick_tray = proto.pick_tray(),
      .target_tray_key = proto.target_tray_key(),
      .initial_prompt = proto.initial_prompt(),
      .quoted_text = proto.quoted_text(),
      .quoted_source = proto.quoted_source(),
      .quoted_language = proto.quoted_language(),
      .submit = proto.submit(),
      .repository_root = proto.repository_root(),
      .branch = proto.branch(),
      .ledger_item_id = proto.ledger_item_id(),
      .nickname = proto.nickname(),
  };
  action.panes.reserve(static_cast<std::size_t>(proto.panes_size()));
  for (std::uint64_t const pane : proto.panes()) {
    action.panes.push_back(pane);
  }
  return action;
}

std::optional<BrowserLedgerActionPayload> parse_browser_ledger_action(
    std::string_view const payload) {
  ledger_wire::BrowserLedgerAction proto;
  if (!google::protobuf::json::JsonStringToMessage(payload, &proto, browser_action_parse_options())
           .ok()) {
    return std::nullopt;
  }
  BrowserLedgerActionPayload action{
      .action = proto.action(),
      .item_id = proto.item_id(),
      .title = proto.title(),
      .details = proto.details(),
      .repository_root = proto.repository_root(),
      .suggested_branch = proto.suggested_branch(),
      .tags = {},
      .status = proto.status(),
      .created_by = proto.created_by(),
      .dispatch_mode = proto.dispatch_mode(),
      .provider = proto.provider(),
      .tray_mode = proto.tray_mode(),
      .target_tray_key = proto.target_tray_key(),
      .branch = proto.branch(),
      .initial_prompt = proto.initial_prompt(),
      .focus = proto.focus(),
      .scorer = proto.scorer(),
      .score = proto.has_score() ? std::optional<int>(proto.score()) : std::nullopt,
      .priority_scores = {},
      .clear_priority_scores = {},
  };
  action.tags.reserve(static_cast<std::size_t>(proto.tags_size()));
  for (std::string const& tag : proto.tags()) {
    action.tags.push_back(tag);
  }
  action.priority_scores.reserve(static_cast<std::size_t>(proto.priority_scores_size()));
  for (ledger_wire::LedgerPriorityScoreWire const& entry : proto.priority_scores()) {
    action.priority_scores.push_back(BrowserLedgerPriorityScorePayload{
        .scorer = entry.scorer(),
        .score = entry.score(),
    });
  }
  action.clear_priority_scores.reserve(static_cast<std::size_t>(proto.clear_scorers_size()));
  for (std::string const& scorer : proto.clear_scorers()) {
    action.clear_priority_scores.push_back(scorer);
  }
  return action;
}

std::optional<std::string> serialize_open_prompt_composer_event(
    AgentProvider const provider, TrayId const& tray_id, QuotedPromptContext const& quoted,
    std::optional<std::string_view> const tray_label) {
  view_wire::PromptComposerEvent message;
  message.set_event("openPromptComposer");
  message.set_mode("newAgent");
  message.set_provider(std::string(agent_provider_wire_name(provider)));
  message.set_tray_key(tray_id.key());
  message.set_tray_label(tray_label.has_value() && !tray_label->empty() ? std::string(*tray_label)
                                                                        : tray_id.label());
  message.set_text(quoted.text);
  message.set_source_label(quoted.source_label);
  message.set_language(quoted.language);
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_open_existing_session_composer_event(
    AgentSession const& session, QuotedPromptContext const& quoted, bool const resuming) {
  view_wire::PromptComposerEvent message;
  message.set_event("openPromptComposer");
  message.set_mode("existingSession");
  message.set_session_id(session.id.value());
  message.set_provider(std::string(agent_provider_wire_name(session.provider)));
  message.set_provider_label(std::string(agent_provider_display_name(session.provider)));
  message.set_tray_key(session.location.tray_key);
  message.set_tray_label(session.location.tray_label);
  message.set_pane_id(std::to_string(session.location.pane_id.value()));
  message.set_text(quoted.text);
  message.set_source_label(quoted.source_label);
  message.set_language(quoted.language);
  message.set_resuming(resuming);
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_file_search_results_event(FileSearchResponse const& response) {
  view_wire::FileSearchResultsEvent message;
  message.set_event("fileSearchResults");
  message.set_search_id(response.search_id);
  message.set_root_directory(response.root_directory);
  message.set_total_matches(static_cast<std::uint32_t>(response.total_matches));
  message.set_truncated(response.truncated);
  if (response.error.has_value()) {
    message.set_error(*response.error);
  }
  for (FileSearchItem const& item : response.items) {
    view_wire::FileSearchItemEvent* const entry = message.add_items();
    entry->set_relative_path(item.relative_path);
    entry->set_absolute_path(item.absolute_path);
    entry->set_match_count(item.match_count);
    entry->set_first_line(item.first_line);
    entry->set_first_snippet(item.first_snippet);
  }
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_file_search_preview_event(std::uint64_t const preview_id,
                                                               FilePreviewResponse const& preview) {
  view_wire::FileSearchPreviewEvent message;
  message.set_event("fileSearchPreview");
  message.set_preview_id(preview_id);
  message.set_path(preview.path);
  message.set_start_line(preview.start_line);
  message.set_highlight_line(preview.highlight_line);
  if (preview.error.has_value()) {
    message.set_error(*preview.error);
  }
  for (std::string const& line : preview.lines) {
    message.add_lines(line);
  }
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_selection_search_paste_event(std::string_view text) {
  constexpr std::size_t MAX_SELECTION_SEARCH_PASTE_BYTES = 4096U;
  if (text.size() > MAX_SELECTION_SEARCH_PASTE_BYTES) {
    std::size_t limit = MAX_SELECTION_SEARCH_PASTE_BYTES;
    while (limit > 0U && (static_cast<unsigned char>(text[limit]) & 0xC0U) == 0x80U) {
      --limit;
    }
    text = text.substr(0U, limit);
  }
  view_wire::SelectionSearchPasteEvent message;
  message.set_event("selectionSearchPaste");
  message.set_text(std::string(text));
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_selection_search_edit_result_event(
    std::optional<std::string> const& edited_text) {
  view_wire::SelectionSearchEditResultEvent message;
  message.set_event("selectionSearchEditResult");
  message.set_applied(edited_text.has_value());
  if (edited_text.has_value()) {
    message.set_text(*edited_text);
  }
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_selection_search_history_event(
    std::vector<std::string> const& entries) {
  view_wire::SelectionSearchHistoryEvent message;
  message.set_event("selectionSearchHistory");
  for (std::string const& entry : entries) {
    message.add_entries(entry);
  }
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_selection_search_history_picked_event(
    std::string_view const text) {
  view_wire::SelectionSearchHistoryPickedEvent message;
  message.set_event("selectionSearchHistoryPicked");
  message.set_text(std::string(text));
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_host_resources_event(HostResourcesStatus const& usage) {
  if (!usage.has_any()) {
    return std::nullopt;
  }
  view_wire::HostResourcesEvent message;
  message.set_event("hostResources");
  if (usage.cpu_percent.has_value()) {
    message.set_cpu_percent(usage.cpu_percent->value());
  }
  if (usage.memory_percent.has_value()) {
    message.set_memory_percent(usage.memory_percent->value());
  }
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_pane_resized_event(std::string_view const tray_key,
                                                        PaneId const pane_id,
                                                        base::TerminalSize const size) {
  if (tray_key.empty() || size.rows <= 0 || size.cols <= 0) {
    return std::nullopt;
  }
  view_wire::PaneResizedEvent message;
  message.set_event("paneResized");
  message.set_tray_key(std::string(tray_key));
  message.set_pane_id(std::to_string(pane_id.value()));
  message.set_rows(size.rows);
  message.set_cols(size.cols);
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_clipboard_sync_payload(ClipboardEntry const& entry,
                                                            std::string_view const source_label) {
  clipboard_wire::ClipboardSyncPayload message;
  message.set_entry_id(entry.metadata.id.value());
  message.set_sequence(entry.metadata.sequence);
  message.set_sha256_hex(entry.metadata.sha256_hex);
  message.set_source(std::string(source_label));
  message.set_text(entry.text);
  std::string json;
  if (!google::protobuf::json::MessageToJsonString(message, &json).ok()) {
    return std::nullopt;
  }
  return json;
}

std::optional<std::string> serialize_open_ledger_dispatch_event(std::string_view const item_id) {
  if (item_id.empty()) {
    return std::nullopt;
  }
  ledger_wire::OpenLedgerDispatchEvent message;
  message.set_event("openLedgerDispatch");
  message.set_item_id(std::string(item_id));
  return serialize_ui_proto(message);
}

}  // namespace moe::parent
