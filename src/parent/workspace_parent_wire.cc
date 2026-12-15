#include "src/parent/workspace_parent_wire.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/base/sha256.h"
#include "src/parent/agent/provider_event_wire.pb.h"
#include "src/parent/clipboard/clipboard_wire.pb.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_review_reducer.h"
#include "src/parent/discussion/discussion_wire.pb.h"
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
      .confirmation_generation = proto.confirmation_generation(),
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

std::optional<BrowserDiscussionActionPayload> parse_browser_discussion_action(
    std::string_view const payload) {
  discussion_wire::BrowserDiscussionAction proto;
  if (!google::protobuf::json::JsonStringToMessage(payload, &proto, browser_action_parse_options())
           .ok()) {
    return std::nullopt;
  }
  BrowserDiscussionActionPayload action{
      .summary_revision = proto.summary_revision(),
      .confirmation_generation = proto.confirmation_generation(),
      .participants = {},
      .answered_decision_ids = {},
      .selected_options = {},
      .action = proto.action(),
      .discussion_id = proto.discussion_id(),
      .topic = proto.topic(),
      .workspace_path = proto.workspace_path(),
      .tray_key = proto.tray_key(),
      .message = proto.message(),
      .provider = proto.provider(),
      .prompt = proto.prompt(),
      .direction = proto.direction(),
      .ledger_item_id = proto.ledger_item_id(),
      .request_id = proto.request_id(),
      .from_field = proto.from_field(),
      .checkpoint_id = proto.checkpoint_id(),
      .test_output = proto.test_output(),
      .mode = proto.mode(),
      .manager_provider = proto.manager_provider(),
      .autopilot_implementer = proto.has_autopilot_implementer()
                                   ? std::optional<std::string>(proto.autopilot_implementer())
                                   : std::nullopt,
      .from_index = proto.from_index(),
      .max_turns = proto.max_turns(),
      .from_prose_byte_offset = proto.from_prose_byte_offset(),
      .from_option_index = proto.from_option_index(),
      .from_aux_byte_offset = proto.from_aux_byte_offset(),
      .from_byte_offset = proto.from_byte_offset(),
      .pass_number = proto.pass_number(),
      .confirmed = proto.confirmed(),
      .allow_replace_live_implementer = proto.allow_replace_live_implementer(),
      .from_aux_continuation = proto.from_aux_continuation(),
      .autopilot = proto.has_autopilot() ? std::optional<bool>(proto.autopilot()) : std::nullopt,
  };
  action.participants.reserve(static_cast<std::size_t>(proto.participants_size()));
  for (std::string const& participant : proto.participants()) {
    action.participants.push_back(participant);
  }
  action.answered_decision_ids.reserve(
      static_cast<std::size_t>(proto.answered_decision_ids_size()));
  for (std::string const& decision_id : proto.answered_decision_ids()) {
    action.answered_decision_ids.push_back(decision_id);
  }
  action.selected_options.reserve(static_cast<std::size_t>(proto.selected_options_size()));
  for (discussion_wire::BrowserDiscussionSelectedOption const& opt : proto.selected_options()) {
    action.selected_options.push_back(BrowserDiscussionSelectedOptionPayload{
        .decision_id = opt.decision_id(),
        .option_index = opt.option_index(),
        .option_token = opt.option_token(),
    });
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

std::string discussion_option_token(std::string_view const full_option_text) {
  return base::sha256_hex(full_option_text).substr(0U, 16U);
}

std::optional<std::string> serialize_open_discussion_event(
    DiscussionId const& discussion_id, std::optional<QuotedPromptContext> const& quoted) {
  discussion_wire::OpenDiscussionEvent message;
  message.set_event("openDiscussion");
  message.set_discussion_id(discussion_id.value());
  if (quoted.has_value() && !quoted->text.empty()) {
    constexpr std::size_t MAX_DISCUSSION_QUOTE_BYTES = static_cast<std::size_t>(16U) * 1024U;
    std::string_view text = quoted->text;
    if (text.size() > MAX_DISCUSSION_QUOTE_BYTES) {
      std::size_t limit = MAX_DISCUSSION_QUOTE_BYTES;
      while (limit > 0U && (static_cast<unsigned char>(text[limit]) & 0xC0U) == 0x80U) {
        --limit;
      }
      text = text.substr(0U, limit);
    }
    message.set_quoted_text(std::string(text));
    if (!quoted->source_label.empty()) {
      message.set_quoted_source(quoted->source_label);
    }
    if (!quoted->language.empty()) {
      message.set_quoted_language(quoted->language);
    }
  }
  return serialize_ui_proto(message);
}

namespace {

std::string_view discussion_state_wire_name(AgentSessionState const state) noexcept {
  switch (state) {
    case AgentSessionState::NEEDS_ACTION:
      return "action";
    case AgentSessionState::UNREAD_FINISHED:
      return "unread";
    case AgentSessionState::WORKING:
      return "working";
    case AgentSessionState::SEEN_IDLE:
      return "idle";
    case AgentSessionState::CLOSED:
      return "closed";
    case AgentSessionState::ARCHIVED:
      return "archived";
  }
  return "idle";
}

std::string_view discussion_consensus_wire_name(DiscussionPointConsensus const consensus) noexcept {
  switch (consensus) {
    case DiscussionPointConsensus::CONTROVERSIAL:
      return "controversial";
    case DiscussionPointConsensus::PENDING:
      return "pending";
    case DiscussionPointConsensus::AGREED:
      return "agreed";
    case DiscussionPointConsensus::SYNTHESIZED:
      return "synthesized";
  }
  return "pending";
}

std::string_view discussion_stance_wire_name(DiscussionPointStanceKind const stance) noexcept {
  switch (stance) {
    case DiscussionPointStanceKind::SUPPORT:
      return "support";
    case DiscussionPointStanceKind::DISSENT:
      return "dissent";
  }
  return "support";
}

std::string_view discussion_role_wire_name(DiscussionTurnRole const role) noexcept {
  switch (role) {
    case DiscussionTurnRole::PROPOSER:
      return "proposer";
    case DiscussionTurnRole::REVIEWER:
      return "reviewer";
    case DiscussionTurnRole::CONTRIBUTOR:
      return "contributor";
    case DiscussionTurnRole::SYNTHESIZER:
      return "synthesizer";
  }
  return "proposer";
}

std::string_view discussion_verdict_wire_name(DiscussionTurnVerdict const verdict) noexcept {
  switch (verdict) {
    case DiscussionTurnVerdict::PROPOSAL:
      return "PROPOSAL";
    case DiscussionTurnVerdict::AGREED:
      return "AGREED";
    case DiscussionTurnVerdict::PUSHBACK:
      return "PUSHBACK";
  }
  return "PROPOSAL";
}

std::string_view discussion_hard_block_kind_wire_name(DiscussionHardBlockKind const kind) noexcept {
  return kind == DiscussionHardBlockKind::OPERATIONAL ? "operational" : "user_decision";
}

std::string sanitize_utf8_exact_wire_text(std::string_view const raw, std::size_t const max_bytes) {
  // R10-M3: Preserve every valid UTF-8 code point verbatim (including JSON-escapable ASCII control
  // characters such as form-feed \x0c) while rejecting only embedded NUL or malformed UTF-8 byte
  // sequences and respecting UTF-8 codepoint boundaries at max_bytes.
  std::string out;
  out.reserve(std::min(raw.size(), max_bytes));
  for (std::size_t idx = 0U; idx < raw.size() && out.size() < max_bytes;) {
    auto const b0 = static_cast<unsigned char>(raw[idx]);
    if (b0 < 0x80U) {
      out.push_back(b0 == 0x00U ? '?' : static_cast<char>(b0));
      ++idx;
      continue;
    }
    std::size_t seq_len = 0U;
    bool valid = false;
    if (b0 >= 0xc2U && b0 <= 0xdfU && idx + 2U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      valid = (b1 >= 0x80U && b1 <= 0xbfU);
      seq_len = 2U;
    } else if (b0 >= 0xe0U && b0 <= 0xefU && idx + 3U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xe0U) {
        b1_ok = (b1 >= 0xa0U && b1 <= 0xbfU);
      } else if (b0 == 0xedU) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x9fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU);
      seq_len = 3U;
    } else if (b0 >= 0xf0U && b0 <= 0xf4U && idx + 4U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      auto const b3 = static_cast<unsigned char>(raw[idx + 3U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xf0U) {
        b1_ok = (b1 >= 0x90U && b1 <= 0xbfU);
      } else if (b0 == 0xf4U) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x8fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU) && (b3 >= 0x80U && b3 <= 0xbfU);
      seq_len = 4U;
    }
    if (valid && out.size() + seq_len <= max_bytes) {
      out.append(raw.substr(idx, seq_len));
      idx += seq_len;
    } else if (valid) {
      break;
    } else {
      out.push_back('?');
      ++idx;
    }
  }
  return out;
}

std::string sanitize_utf8_wire_text(std::string_view const raw, std::size_t const max_bytes) {
  std::string out;
  out.reserve(std::min(raw.size(), max_bytes));
  for (std::size_t idx = 0U; idx < raw.size() && out.size() < max_bytes;) {
    auto const b0 = static_cast<unsigned char>(raw[idx]);
    if (b0 < 0x80U) {
      if (b0 == '\n' || b0 == '\r' || b0 == '\t' || (b0 >= 0x20U && b0 != 0x7fU)) {
        out.push_back(static_cast<char>(b0));
      } else {
        out.push_back('?');
      }
      ++idx;
      continue;
    }
    std::size_t seq_len = 0U;
    bool valid = false;
    if (b0 >= 0xc2U && b0 <= 0xdfU && idx + 2U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      valid = (b1 >= 0x80U && b1 <= 0xbfU);
      seq_len = 2U;
    } else if (b0 >= 0xe0U && b0 <= 0xefU && idx + 3U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xe0U) {
        b1_ok = (b1 >= 0xa0U && b1 <= 0xbfU);
      } else if (b0 == 0xedU) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x9fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU);
      seq_len = 3U;
    } else if (b0 >= 0xf0U && b0 <= 0xf4U && idx + 4U <= raw.size()) {
      auto const b1 = static_cast<unsigned char>(raw[idx + 1U]);
      auto const b2 = static_cast<unsigned char>(raw[idx + 2U]);
      auto const b3 = static_cast<unsigned char>(raw[idx + 3U]);
      bool b1_ok = (b1 >= 0x80U && b1 <= 0xbfU);
      if (b0 == 0xf0U) {
        b1_ok = (b1 >= 0x90U && b1 <= 0xbfU);
      } else if (b0 == 0xf4U) {
        b1_ok = (b1 >= 0x80U && b1 <= 0x8fU);
      }
      valid = b1_ok && (b2 >= 0x80U && b2 <= 0xbfU) && (b3 >= 0x80U && b3 <= 0xbfU);
      seq_len = 4U;
    }
    if (valid && out.size() + seq_len <= max_bytes) {
      out.append(raw.substr(idx, seq_len));
      idx += seq_len;
    } else if (valid) {
      break;
    } else {
      out.push_back('?');
      ++idx;
    }
  }
  return out;
}

std::string middle_elide_utf8_wire_text(std::string_view const raw, std::size_t const max_bytes,
                                        bool& truncated) {
  std::string sanitized = sanitize_utf8_wire_text(raw, raw.size());
  if (sanitized.size() <= max_bytes) {
    return sanitized;
  }
  truncated = true;
  constexpr std::string_view ELLIPSIS = " ... ";
  if (max_bytes <= ELLIPSIS.size() + 4U) {
    return sanitize_utf8_wire_text(sanitized, max_bytes);
  }
  std::size_t const body_budget = max_bytes - ELLIPSIS.size();
  std::size_t head_len = body_budget / 2U;
  std::size_t const tail_budget = body_budget - head_len;
  while (head_len > 0U && (static_cast<unsigned char>(sanitized[head_len]) & 0xC0U) == 0x80U) {
    --head_len;
  }
  std::size_t tail_start = sanitized.size() - tail_budget;
  while (tail_start < sanitized.size() &&
         (static_cast<unsigned char>(sanitized[tail_start]) & 0xC0U) == 0x80U) {
    ++tail_start;
  }
  if (tail_start <= head_len) {
    return sanitize_utf8_wire_text(sanitized, max_bytes);
  }
  std::string out;
  out.reserve(head_len + ELLIPSIS.size() + (sanitized.size() - tail_start));
  out.append(sanitized.data(), head_len);
  out.append(ELLIPSIS);
  out.append(sanitized.data() + tail_start, sanitized.size() - tail_start);
  return out;
}

}  // namespace

std::optional<std::string> serialize_discussion_detail_event(
    Discussion const& discussion, std::optional<std::size_t> const priority_rank,
    bool const has_live_implementer, std::size_t const max_bytes,
    std::optional<DiscussionLiveProgress> const& live_progress) {
  constexpr std::size_t MAX_DETAIL_NUDGES = 20U;
  constexpr std::size_t MAX_DETAIL_NUDGE_BYTES = 4096U;
  constexpr std::size_t MAX_DETAIL_HANDOFF_PREVIEW_BYTES = static_cast<std::size_t>(64U) * 1024U;

  discussion_wire::DiscussionDetailEvent envelope;
  envelope.set_event("discussionDetail");
  discussion_wire::DiscussionDetailPayload* const out = envelope.mutable_discussion();
  out->set_id(discussion.id.value());
  out->set_topic(sanitize_utf8_wire_text(discussion.topic, 1024U));
  out->set_tray_key(discussion.location.tray_key);
  out->set_tray_label(sanitize_utf8_wire_text(discussion.location.tray_label, 256U));
  out->set_workspace_path(discussion.location.workspace_path.string());
  out->set_is_git_repository(discussion.location.is_git_repository);
  out->set_state(std::string(discussion_state_wire_name(discussion.state)));
  out->set_state_label(std::string(agent_state_label(discussion.state)));
  out->set_resolution_status(
      std::string(discussion_resolution_wire_name(discussion.resolution_status)));
  out->set_resolution_label(
      std::string(discussion_resolution_status_label(discussion.resolution_status)));
  if (discussion.needs_action_reason.has_value()) {
    out->set_needs_action_reason(sanitize_utf8_wire_text(
        discussion_needs_action_reason_label(*discussion.needs_action_reason), 256U));
  }
  if (discussion.status_detail.has_value()) {
    out->set_status_detail(sanitize_utf8_wire_text(*discussion.status_detail, 2048U));
  }
  out->set_paused(discussion.paused);
  out->set_burst_in_progress(discussion.burst_in_progress);
  out->set_burst_number(discussion.burst_number);
  out->set_burst_turns_completed(discussion.burst_turns_completed);
  out->set_turn_count(static_cast<std::uint32_t>(discussion.turns.size()));
  out->set_summary_revision(discussion.summary_revision);
  out->set_last_seen_summary_revision(discussion.last_seen_summary_revision);
  out->set_handoff_summary_revision(discussion.handoff_summary_revision);
  out->set_summary_truncated(false);
  out->set_total_batched_user_decisions(
      static_cast<std::uint32_t>(discussion.batched_user_decisions.size()));
  out->set_decisions_truncated(false);
  if (priority_rank.has_value()) {
    out->set_priority_rank(static_cast<std::uint32_t>(*priority_rank));
  }
  out->set_mode(std::string(discussion_mode_wire_name(discussion.mode)));
  out->set_mode_label(std::string(discussion_mode_label(discussion.mode)));
  if (discussion.manager_provider.has_value()) {
    out->set_manager_provider(std::string(agent_provider_wire_name(*discussion.manager_provider)));
    out->set_manager_provider_label(
        std::string(agent_provider_display_name(*discussion.manager_provider)));
  }
  out->set_autopilot_enabled(discussion.autopilot_enabled);
  if (discussion.autopilot_implementer_provider.has_value()) {
    out->set_autopilot_implementer_provider(
        std::string(agent_provider_wire_name(*discussion.autopilot_implementer_provider)));
    out->set_autopilot_implementer_provider_label(
        std::string(agent_provider_display_name(*discussion.autopilot_implementer_provider)));
  }
  if (std::optional<AgentProvider> const effective_impl =
          resolve_autopilot_implementer_provider(discussion);
      effective_impl.has_value()) {
    out->set_autopilot_effective_implementer_provider(
        std::string(agent_provider_wire_name(*effective_impl)));
    out->set_autopilot_effective_implementer_provider_label(
        std::string(agent_provider_display_name(*effective_impl)));
  }
  for (AgentProvider const participant : discussion.participants) {
    discussion_wire::DiscussionParticipantEvent* const entry = out->add_participants();
    entry->set_wire(std::string(agent_provider_wire_name(participant)));
    entry->set_label(std::string(agent_provider_display_name(participant)));
  }
  if (!discussion.active_turns.empty()) {
    DiscussionActiveTurn const& primary = discussion.active_turns.front();
    out->set_active_turn_provider(std::string(agent_provider_wire_name(primary.provider)));
    out->set_active_turn_provider_label(std::string(agent_provider_display_name(primary.provider)));
    out->set_active_turn_role(std::string(discussion_role_wire_name(primary.role)));
    if (primary.started_at.has_value()) {
      out->set_active_turn_started_at_ms(primary.started_at->milliseconds_since_epoch());
    }
    for (DiscussionActiveTurn const& active : discussion.active_turns) {
      discussion_wire::DiscussionActiveTurnEvent* const out_active = out->add_active_turns();
      out_active->set_attempt_id(active.attempt_id);
      out_active->set_provider(std::string(agent_provider_wire_name(active.provider)));
      out_active->set_provider_label(std::string(agent_provider_display_name(active.provider)));
      out_active->set_role(std::string(discussion_role_wire_name(active.role)));
      if (active.started_at.has_value()) {
        out_active->set_started_at_ms(active.started_at->milliseconds_since_epoch());
      }
    }
  }
  if (live_progress.has_value()) {
    out->set_live_step_count(live_progress->step_count);
    if (!live_progress->current_activity.empty()) {
      out->set_live_activity(sanitize_utf8_wire_text(live_progress->current_activity, 256U));
    }
    for (std::string const& item : live_progress->recent_activities) {
      out->add_live_recent_activities(sanitize_utf8_wire_text(item, 256U));
    }
    out->set_live_updated_at_ms(live_progress->updated_at.milliseconds_since_epoch());
  }
  if (discussion.bound_implementer_session_id.has_value()) {
    out->set_bound_implementer_session_id(discussion.bound_implementer_session_id->value());
  }
  if (discussion.bound_implementer_provider.has_value()) {
    out->set_bound_implementer_provider(
        std::string(agent_provider_wire_name(*discussion.bound_implementer_provider)));
    out->set_bound_implementer_provider_label(
        std::string(agent_provider_display_name(*discussion.bound_implementer_provider)));
  }
  std::string orig_approved_exact;
  if (discussion.approved_handoff_prompt.has_value()) {
    orig_approved_exact = sanitize_utf8_exact_wire_text(*discussion.approved_handoff_prompt,
                                                        discussion.approved_handoff_prompt->size());
    out->set_approved_handoff_prompt(orig_approved_exact);
    if (orig_approved_exact != *discussion.approved_handoff_prompt) {
      out->set_approved_handoff_prompt_truncated(true);
    }
  }
  std::string const raw_preview = build_discussion_handoff_prompt(discussion);
  std::string const orig_preview_exact =
      sanitize_utf8_exact_wire_text(raw_preview, raw_preview.size());
  std::string const initial_preview =
      sanitize_utf8_exact_wire_text(orig_preview_exact, MAX_DETAIL_HANDOFF_PREVIEW_BYTES);
  out->set_handoff_prompt_preview(initial_preview);
  if (initial_preview != orig_preview_exact) {
    out->set_handoff_prompt_preview_truncated(true);
  }
  std::optional<std::string> const handoff_ineligible =
      discussion_handoff_ineligible_reason(discussion);
  out->set_handoff_eligible(!handoff_ineligible.has_value());
  if (handoff_ineligible.has_value()) {
    out->set_handoff_ineligible_reason(sanitize_utf8_wire_text(*handoff_ineligible, 512U));
  }
  out->set_has_live_implementer(has_live_implementer);
  bool const can_review_diff = discussion.state != AgentSessionState::ARCHIVED &&
                               discussion.state != AgentSessionState::WORKING &&
                               discussion.location.is_git_repository &&
                               discussion.bound_implementer_session_id.has_value() &&
                               discussion.bound_implementer_provider.has_value() &&
                               resolve_coding_reviewer_provider(discussion).has_value();
  out->set_can_review_diff(can_review_diff);
  if (CodingReviewCheckpoint const* const chk = latest_review_checkpoint(discussion);
      chk != nullptr) {
    discussion_wire::CodingReviewCheckpointEvent* const rev =
        out->mutable_active_review_checkpoint();
    rev->set_id(chk->id.value());
    rev->set_pass_number(chk->pass_number);
    rev->set_burst_turns_completed(chk->burst_turns_completed);
    rev->set_implementer_session_id(chk->implementer_session_id.value());
    rev->set_implementer_provider(std::string(agent_provider_wire_name(chk->implementer_provider)));
    rev->set_implementer_provider_label(
        std::string(agent_provider_display_name(chk->implementer_provider)));
    rev->set_reviewer_provider(std::string(agent_provider_wire_name(chk->reviewer_provider)));
    rev->set_reviewer_provider_label(
        std::string(agent_provider_display_name(chk->reviewer_provider)));
    rev->set_status(std::string(review_checkpoint_status_wire_name(chk->status)));
    rev->set_status_label(std::string(review_checkpoint_status_label(chk->status)));
    if (chk->snapshot_fingerprint.has_value()) {
      rev->set_snapshot_fingerprint(chk->snapshot_fingerprint->value());
    }
    rev->set_base_commit(chk->base_commit);
    rev->set_head_commit(chk->head_commit);
    rev->set_snapshot_incomplete(chk->snapshot_incomplete);
    for (std::string const& reason : chk->incomplete_reasons) {
      rev->add_incomplete_reasons(sanitize_utf8_wire_text(reason, 256U));
    }
    if (chk->status_notice.has_value()) {
      rev->set_status_notice(sanitize_utf8_wire_text(*chk->status_notice, 512U));
    }
    rev->set_reviewer_summary(sanitize_utf8_wire_text(chk->reviewer_summary, 4096U));
    for (std::string const& ref : chk->reviewer_refs) {
      rev->add_reviewer_refs(ref);
    }
    for (ReviewFindingSummary const& f : compute_review_finding_summaries(*chk)) {
      discussion_wire::ReviewFindingSummaryEvent* const out_f = rev->add_findings();
      out_f->set_finding_id(f.finding.finding_id);
      out_f->set_resolution_revision(f.finding.resolution_revision);
      out_f->set_title(sanitize_utf8_wire_text(f.finding.title, 256U));
      out_f->set_proposed_resolution(sanitize_utf8_wire_text(f.finding.proposed_resolution, 1024U));
      for (std::string const& ref : f.finding.refs) {
        out_f->add_refs(ref);
      }
      out_f->set_consensus(std::string(discussion_consensus_wire_name(f.consensus)));
      out_f->set_consensus_label(std::string(discussion_point_consensus_label(f.consensus)));
      for (ReviewFindingStance const& st : f.stances) {
        discussion_wire::ReviewFindingStanceEvent* const out_st = out_f->add_stances();
        out_st->set_provider(std::string(agent_provider_wire_name(st.provider)));
        out_st->set_provider_label(std::string(agent_provider_display_name(st.provider)));
        out_st->set_stance(std::string(discussion_stance_wire_name(st.stance)));
        out_st->set_stance_label(std::string(discussion_stance_label(st.stance)));
        out_st->set_rationale(sanitize_utf8_wire_text(st.rationale, 512U));
        if (st.alternative.has_value()) {
          out_st->set_alternative(sanitize_utf8_wire_text(*st.alternative, 512U));
        }
        out_st->set_pass_number(st.pass_number);
      }
      for (AgentProvider const pending : f.pending_providers) {
        discussion_wire::DiscussionParticipantEvent* const entry = out_f->add_pending_providers();
        entry->set_wire(std::string(agent_provider_wire_name(pending)));
        entry->set_label(std::string(agent_provider_display_name(pending)));
      }
    }
    for (ImplementerReviewReply const& r : chk->implementer_replies) {
      discussion_wire::ImplementerReviewReplyEvent* const out_r = rev->add_implementer_replies();
      out_r->set_pass_number(r.pass_number);
      out_r->set_kind(std::string(review_reply_kind_wire_name(r.kind)));
      out_r->set_summary(sanitize_utf8_wire_text(r.summary, 1024U));
      for (std::string const& ref : r.refs) {
        out_r->add_refs(ref);
      }
      for (std::string const& test_entry : r.tests_run) {
        out_r->add_tests_run(sanitize_utf8_wire_text(test_entry, 256U));
      }
    }
    rev->set_can_send_to_implementer(chk->status == ReviewCheckpointStatus::FINDINGS_READY &&
                                     has_live_implementer &&
                                     discussion.state != AgentSessionState::ARCHIVED);
  }
  if (discussion.ledger_item_id.has_value()) {
    out->set_ledger_item_id(*discussion.ledger_item_id);
  }
  out->set_current_brief(discussion.current_brief);
  for (std::string const& assumption : discussion.working_assumptions) {
    out->add_working_assumptions(assumption);
  }
  for (std::string const& ref : discussion.current_refs) {
    out->add_current_refs(ref);
  }

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  for (DiscussionPointSummary const& summary : summaries) {
    discussion_wire::DiscussionPointSummaryEvent* const pt = out->add_points();
    pt->set_point_id(summary.point.id.value());
    pt->set_revision(summary.point.revision);
    pt->set_title(summary.point.title);
    pt->set_recommendation(summary.point.recommendation);
    if (summary.point.raised_by.has_value()) {
      pt->set_raised_by(std::string(agent_provider_wire_name(*summary.point.raised_by)));
      pt->set_raised_by_label(std::string(agent_provider_display_name(*summary.point.raised_by)));
    }
    pt->set_outside_signed_off_brief(summary.point.outside_signed_off_brief);
    pt->set_consensus(std::string(discussion_consensus_wire_name(summary.consensus)));
    pt->set_consensus_label(std::string(discussion_point_consensus_label(summary.consensus)));
    for (DiscussionPointStance const& stance : summary.stances) {
      discussion_wire::DiscussionPointStanceEvent* const st = pt->add_stances();
      st->set_provider(std::string(agent_provider_wire_name(stance.provider)));
      st->set_provider_label(std::string(agent_provider_display_name(stance.provider)));
      st->set_stance(std::string(discussion_stance_wire_name(stance.stance)));
      st->set_stance_label(std::string(discussion_stance_label(stance.stance)));
      st->set_rationale(stance.rationale);
      if (stance.alternative.has_value()) {
        st->set_alternative(*stance.alternative);
        for (AgentProvider const alt_pending :
             compute_alternative_pending_providers(discussion, summary, stance)) {
          discussion_wire::DiscussionParticipantEvent* const entry =
              st->add_alternative_pending_providers();
          entry->set_wire(std::string(agent_provider_wire_name(alt_pending)));
          entry->set_label(std::string(agent_provider_display_name(alt_pending)));
        }
      }
      st->set_turn_number(stance.turn_number);
    }
    for (AgentProvider const pending : summary.pending_providers) {
      discussion_wire::DiscussionParticipantEvent* const entry = pt->add_pending_providers();
      entry->set_wire(std::string(agent_provider_wire_name(pending)));
      entry->set_label(std::string(agent_provider_display_name(pending)));
    }
  }

  for (DiscussionUserDecision const& dec : discussion.batched_user_decisions) {
    discussion_wire::DiscussionUserDecisionEvent* const entry = out->add_batched_user_decisions();
    entry->set_id(dec.id);
    entry->set_question(dec.question);
    entry->set_option_start_index(0U);
    entry->set_total_options(static_cast<std::uint32_t>(dec.options.size()));
    for (std::string const& opt : dec.options) {
      entry->add_options(opt);
      entry->add_option_tokens(discussion_option_token(opt));
    }
    entry->set_recommendation(dec.recommendation);
  }

  for (DiscussionTrailItem const& trail : discussion.curated_trail) {
    discussion_wire::DiscussionTrailItemEvent* const entry = out->add_curated_trail();
    entry->set_title(trail.title);
    entry->set_attribution(trail.attribution);
    entry->set_summary(trail.summary);
    for (std::uint32_t const src_turn : trail.source_turns) {
      entry->add_source_turns(src_turn);
    }
  }

  out->set_total_nudges(static_cast<std::uint32_t>(discussion.nudges.size()));
  std::size_t const nudge_start = discussion.nudges.size() > MAX_DETAIL_NUDGES
                                      ? discussion.nudges.size() - MAX_DETAIL_NUDGES
                                      : 0U;
  for (std::size_t idx = nudge_start; idx < discussion.nudges.size(); ++idx) {
    DiscussionUserNudge const& nudge = discussion.nudges[idx];
    discussion_wire::DiscussionUserNudgeEvent* const entry = out->add_nudges();
    entry->set_sequence(nudge.sequence);
    entry->set_message(sanitize_utf8_wire_text(nudge.message, MAX_DETAIL_NUDGE_BYTES));
    for (std::string const& dec_id : nudge.answered_decision_ids) {
      entry->add_answered_decision_ids(dec_id);
    }
    entry->set_addressed(nudge.addressed);
  }

  if (!discussion.last_failure_diagnostics.empty()) {
    constexpr std::size_t MAX_DIAG_BYTES = 4096U;
    out->set_last_failure_diagnostics(
        sanitize_utf8_wire_text(discussion.last_failure_diagnostics, MAX_DIAG_BYTES));
  }

  std::size_t const max_detail_event_bytes = std::max<std::size_t>(max_bytes, 1024U);
  std::optional<std::string> serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  bool const had_approved_prompt =
      out->has_approved_handoff_prompt() && !out->approved_handoff_prompt().empty();

  // Pass 1: compact verbose previews & diagnostics while preserving actionable decisions & stances.
  out->set_summary_truncated(true);
  std::string const pass1_preview = sanitize_utf8_exact_wire_text(orig_preview_exact, 4096U);
  if (pass1_preview != orig_preview_exact) {
    out->set_handoff_prompt_preview_truncated(true);
  }
  out->set_handoff_prompt_preview(pass1_preview);
  if (out->has_approved_handoff_prompt()) {
    std::string const pass1_approved = sanitize_utf8_exact_wire_text(orig_approved_exact, 4096U);
    if (pass1_approved != orig_approved_exact) {
      out->set_approved_handoff_prompt_truncated(true);
    }
    out->set_approved_handoff_prompt(pass1_approved);
  }
  out->set_current_brief(sanitize_utf8_wire_text(out->current_brief(), 8192U));
  if (out->has_status_detail()) {
    out->set_status_detail(sanitize_utf8_wire_text(out->status_detail(), 512U));
  }
  if (out->has_last_failure_diagnostics()) {
    out->set_last_failure_diagnostics(
        sanitize_utf8_wire_text(out->last_failure_diagnostics(), 1024U));
  }
  for (int i = 0; i < out->nudges_size(); ++i) {
    out->mutable_nudges(i)->set_message(sanitize_utf8_wire_text(out->nudges(i).message(), 512U));
  }
  for (int i = 0; i < out->curated_trail_size(); ++i) {
    out->mutable_curated_trail(i)->set_summary(
        sanitize_utf8_wire_text(out->curated_trail(i).summary(), 512U));
  }
  for (int i = 0; i < out->points_size(); ++i) {
    auto* const pt = out->mutable_points(i);
    pt->set_title(sanitize_utf8_wire_text(pt->title(), 256U));
    pt->set_recommendation(sanitize_utf8_wire_text(pt->recommendation(), 512U));
    for (int j = 0; j < pt->stances_size(); ++j) {
      auto* const st = pt->mutable_stances(j);
      st->set_rationale(sanitize_utf8_wire_text(st->rationale(), 512U));
      if (st->has_alternative()) {
        st->set_alternative(sanitize_utf8_wire_text(st->alternative(), 512U));
      }
    }
  }
  serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  // Pass 2: trim secondary lists and further compact prose while keeping actionable decisions.
  out->set_topic(sanitize_utf8_wire_text(out->topic(), 256U));
  out->set_current_brief(sanitize_utf8_wire_text(out->current_brief(), 2048U));
  std::string const pass2_preview = sanitize_utf8_exact_wire_text(orig_preview_exact, 2048U);
  if (pass2_preview != orig_preview_exact) {
    out->set_handoff_prompt_preview_truncated(true);
  }
  out->set_handoff_prompt_preview(pass2_preview);
  if (out->has_approved_handoff_prompt()) {
    std::string const pass2_approved = sanitize_utf8_exact_wire_text(orig_approved_exact, 1024U);
    if (pass2_approved != orig_approved_exact) {
      out->set_approved_handoff_prompt_truncated(true);
    }
    out->set_approved_handoff_prompt(pass2_approved);
  }
  if (out->has_status_detail()) {
    out->set_status_detail(sanitize_utf8_wire_text(out->status_detail(), 256U));
  }
  out->clear_working_assumptions();
  out->clear_current_refs();
  out->clear_curated_trail();
  if (out->nudges_size() > 3) {
    out->mutable_nudges()->DeleteSubrange(0, out->nudges_size() - 3);
  }
  serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  // Pass 3: drop non-actionable previews/history and halve points (O(log N)) BEFORE touching
  // actionable batched_user_decisions!
  out->clear_nudges();
  if (had_approved_prompt) {
    out->set_approved_handoff_prompt_truncated(true);
  }
  out->clear_approved_handoff_prompt();
  if (!orig_preview_exact.empty()) {
    out->set_handoff_prompt_preview_truncated(true);
  }
  out->clear_handoff_prompt_preview();
  out->clear_last_failure_diagnostics();
  serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }
  while (out->points_size() > 0 && serialized.has_value() &&
         serialized->size() > max_detail_event_bytes) {
    int const drop_count = std::max(1, out->points_size() / 2);
    out->mutable_points()->DeleteSubrange(out->points_size() - drop_count, drop_count);
    serialized = serialize_ui_proto(envelope);
  }
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  // Pass 4: compact long decision questions, recommendations, and options (explicitly setting
  // text_truncated / options_truncated and decisions_truncated=true so clients always offer full
  // lossless retrieval via loadDecisions); drop excess decisions in O(log N) if still over budget.
  for (int i = 0; i < out->batched_user_decisions_size(); ++i) {
    auto* const dec = out->mutable_batched_user_decisions(i);
    std::string const orig_q = dec->question();
    std::string const orig_rec = dec->recommendation();
    std::string const compact_q = sanitize_utf8_wire_text(orig_q, 256U);
    std::string const compact_rec = sanitize_utf8_wire_text(orig_rec, 128U);
    bool const text_was_truncated =
        dec->text_truncated() || compact_q != orig_q || compact_rec != orig_rec;
    dec->set_question(compact_q);
    dec->set_recommendation(compact_rec);
    dec->set_text_truncated(text_was_truncated);
    bool opts_elided = dec->options_elided();
    for (int j = 0; j < dec->options_size(); ++j) {
      dec->set_options(j, middle_elide_utf8_wire_text(dec->options(j), 128U, opts_elided));
    }
    bool const opts_truncated = dec->options_truncated() || opts_elided;
    dec->set_options_elided(opts_elided);
    dec->set_options_truncated(opts_truncated);
    if (text_was_truncated || opts_truncated) {
      out->set_decisions_truncated(true);
    }
  }
  serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }
  while (out->batched_user_decisions_size() > 0 && serialized.has_value() &&
         serialized->size() > max_detail_event_bytes) {
    int const drop_count = std::max(1, out->batched_user_decisions_size() / 2);
    out->mutable_batched_user_decisions()->DeleteSubrange(
        out->batched_user_decisions_size() - drop_count, drop_count);
    out->set_decisions_truncated(true);
    serialized = serialize_ui_proto(envelope);
  }
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  // Pass 5: shrink remaining display fields and strip optional identifiers/paths unconditionally
  // so oversized workspace paths or tray keys NEVER push the envelope past max_detail_event_bytes!
  out->set_current_brief(sanitize_utf8_wire_text(out->current_brief(), 256U));
  out->set_topic(sanitize_utf8_wire_text(out->topic(), 128U));
  if (out->has_status_detail()) {
    out->set_status_detail(sanitize_utf8_wire_text(out->status_detail(), 128U));
  }
  if (out->has_handoff_ineligible_reason()) {
    out->set_handoff_ineligible_reason(
        sanitize_utf8_wire_text(out->handoff_ineligible_reason(), 128U));
  }
  serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  out->clear_current_brief();
  out->clear_status_detail();
  out->clear_handoff_ineligible_reason();
  out->clear_needs_action_reason();
  out->clear_active_turn_provider();
  out->clear_active_turn_provider_label();
  out->clear_active_turn_role();
  out->clear_active_turn_started_at_ms();
  out->clear_active_turns();
  out->clear_manager_provider();
  out->clear_manager_provider_label();
  out->clear_autopilot_implementer_provider();
  out->clear_autopilot_implementer_provider_label();
  out->clear_autopilot_effective_implementer_provider();
  out->clear_autopilot_effective_implementer_provider_label();
  out->clear_live_step_count();
  out->clear_live_activity();
  out->clear_live_recent_activities();
  out->clear_live_updated_at_ms();
  out->clear_participants();
  out->clear_bound_implementer_session_id();
  out->clear_bound_implementer_provider();
  out->clear_bound_implementer_provider_label();
  out->clear_ledger_item_id();
  out->clear_tray_label();
  serialized = serialize_ui_proto(envelope);
  if (!serialized.has_value() || serialized->size() <= max_detail_event_bytes) {
    return serialized;
  }

  // Final unconditional fallback: omit oversized workspace_path / tray_key verbatim rather than
  // truncating them into bogus paths or violating max_detail_event_bytes.
  out->clear_workspace_path();
  out->clear_tray_key();
  out->clear_topic();
  return serialize_ui_proto(envelope);
}

std::optional<std::string> serialize_discussion_progress_event(
    Discussion const& discussion, DiscussionLiveProgress const& progress) {
  discussion_wire::DiscussionProgressEvent message;
  message.set_event("discussionProgress");
  message.set_discussion_id(discussion.id.value());
  if (!discussion.active_turns.empty() && discussion.active_turns.front().started_at.has_value()) {
    message.set_active_turn_started_at_ms(
        discussion.active_turns.front().started_at->milliseconds_since_epoch());
  }
  message.set_live_step_count(progress.step_count);
  message.set_live_activity(sanitize_utf8_wire_text(progress.current_activity, 256U));
  for (std::string const& item : progress.recent_activities) {
    message.add_live_recent_activities(sanitize_utf8_wire_text(item, 256U));
  }
  message.set_live_updated_at_ms(progress.updated_at.milliseconds_since_epoch());
  return serialize_ui_proto(message);
}

namespace {

struct WireUtf8ChunkSpec {
  std::size_t offset = 0U;
  std::size_t max_len = 1U;
  bool preserve_control_chars = false;
};

struct WireUtf8ChunkResult {
  std::string text;
  std::size_t end_offset = 0U;
};

WireUtf8ChunkResult slice_wire_utf8_chunk(std::string_view const full,
                                          WireUtf8ChunkSpec const spec) {
  if (spec.offset >= full.size()) {
    return {.text = {}, .end_offset = full.size()};
  }
  std::size_t const remaining = full.size() - spec.offset;
  std::size_t take = std::min(remaining, std::max<std::size_t>(spec.max_len, 1U));
  if (spec.offset + take < full.size()) {
    std::size_t end = spec.offset + take;
    while (end > spec.offset && (static_cast<unsigned char>(full[end]) & 0xC0U) == 0x80U) {
      --end;
    }
    if (end == spec.offset) {
      end = spec.offset + 1U;
      while (end < full.size() && (static_cast<unsigned char>(full[end]) & 0xC0U) == 0x80U) {
        ++end;
      }
    }
    take = end - spec.offset;
  }
  return {
      .text = spec.preserve_control_chars
                  ? sanitize_utf8_exact_wire_text(full.substr(spec.offset, take), take)
                  : sanitize_utf8_wire_text(full.substr(spec.offset, take), take),
      .end_offset = spec.offset + take,
  };
}

bool is_valid_utf8_continuation_offset(std::string_view const full, std::size_t const offset) {
  if (offset == 0U) {
    return true;
  }
  if (offset >= full.size()) {
    return false;
  }
  return (static_cast<unsigned char>(full[offset]) & 0xC0U) != 0x80U;
}

}  // namespace

std::optional<std::string> serialize_discussion_decisions_page_event(
    Discussion const& discussion, DiscussionDecisionsPageRequest const& request) {
  constexpr std::size_t MAX_REQUEST_ID_BYTES = 128U;
  std::size_t const clamped_max_bytes = std::max<std::size_t>(request.max_bytes, 1024U);
  std::size_t const clamped_count =
      std::clamp<std::size_t>(request.max_decisions == 0U ? 10U : request.max_decisions, 1U, 20U);
  std::size_t const total = discussion.batched_user_decisions.size();
  std::string const start_field =
      (request.from_field == "question" || request.from_field == "recommendation" ||
       request.from_field == "option")
          ? std::string(request.from_field)
          : std::string{};
  std::size_t const start_byte_offset = start_field.empty() ? 0U : request.from_byte_offset;

  discussion_wire::DiscussionDecisionsPageEvent message;
  message.set_event("discussionDecisionsPage");
  message.set_discussion_id(discussion.id.value());
  message.set_request_id(sanitize_utf8_wire_text(request.request_id, MAX_REQUEST_ID_BYTES));
  message.set_summary_revision(discussion.summary_revision);
  message.set_total_decisions(static_cast<std::uint32_t>(total));

  auto emit_stale_revision = [&]() -> std::optional<std::string> {
    message.clear_decisions();
    message.set_stale_revision(true);
    message.set_from_index(0U);
    message.set_from_option_index(0U);
    message.clear_from_field();
    message.set_from_byte_offset(0U);
    message.set_next_index(0U);
    message.set_next_option_index(0U);
    message.clear_next_field();
    message.set_next_byte_offset(0U);
    message.set_has_more(false);
    return serialize_ui_proto(message);
  };

  // R9-H2 + R10-M5: Bind decision pages strictly to the authoritative summary revision (rejecting
  // zero/unbound or mismatched revisions) and reject out-of-range continuation cursors instead of
  // clamping them onto mutated decision text!
  if (request.expected_summary_revision != discussion.summary_revision) {
    return emit_stale_revision();
  }
  if (!request.from_field.empty() && start_field.empty()) {
    return emit_stale_revision();
  }
  bool const is_continuation = request.from_index > 0U || request.from_option_index > 0U ||
                               !start_field.empty() || request.from_byte_offset > 0U;
  if (request.from_index > total || (is_continuation && request.from_index >= total)) {
    return emit_stale_revision();
  }
  std::size_t const start = request.from_index;
  std::size_t const start_opt = request.from_option_index;
  if (start < total) {
    DiscussionUserDecision const& first_dec = discussion.batched_user_decisions[start];
    if (start_opt > 0U && start_opt >= first_dec.options.size()) {
      return emit_stale_revision();
    }
    if (!start_field.empty()) {
      if (start_field == "question") {
        std::string const full_q =
            sanitize_utf8_wire_text(first_dec.question, first_dec.question.size());
        if (!is_valid_utf8_continuation_offset(full_q, start_byte_offset)) {
          return emit_stale_revision();
        }
      } else if (start_field == "recommendation") {
        std::string const full_rec =
            sanitize_utf8_wire_text(first_dec.recommendation, first_dec.recommendation.size());
        if (full_rec.empty() || !is_valid_utf8_continuation_offset(full_rec, start_byte_offset)) {
          return emit_stale_revision();
        }
      } else if (start_field == "option") {
        if (start_opt >= first_dec.options.size()) {
          return emit_stale_revision();
        }
        std::string const full_opt = sanitize_utf8_wire_text(first_dec.options[start_opt],
                                                             first_dec.options[start_opt].size());
        if (!is_valid_utf8_continuation_offset(full_opt, start_byte_offset)) {
          return emit_stale_revision();
        }
      }
    }
  }

  message.set_from_index(static_cast<std::uint32_t>(start));
  message.set_from_option_index(static_cast<std::uint32_t>(start_opt));
  message.set_from_field(start_field);
  message.set_from_byte_offset(static_cast<std::uint32_t>(start_byte_offset));

  auto slice_utf8_chunk = [](std::string_view const full,
                             WireUtf8ChunkSpec const spec) -> WireUtf8ChunkResult {
    return slice_wire_utf8_chunk(full, spec);
  };

  auto populate_options = [](discussion_wire::DiscussionUserDecisionEvent* const entry,
                             DiscussionUserDecision const& dec, std::size_t const opt_begin,
                             std::size_t const count) {
    entry->clear_options();
    entry->clear_option_tokens();
    entry->set_option_start_index(static_cast<std::uint32_t>(opt_begin));
    entry->set_total_options(static_cast<std::uint32_t>(dec.options.size()));
    entry->set_option_byte_offset(0U);
    entry->set_option_total_bytes(0U);
    for (std::size_t k = 0U; k < count; ++k) {
      std::string const& opt = dec.options[opt_begin + k];
      entry->add_options(sanitize_utf8_wire_text(opt, opt.size()));
      entry->add_option_tokens(discussion_option_token(opt));
    }
    entry->set_options_truncated((opt_begin + count) < dec.options.size());
  };

  struct DecisionsPageCursor {
    std::size_t next_index = 0U;
    std::size_t next_option_index = 0U;
    std::string next_field;
    std::size_t next_byte_offset = 0U;
    bool has_more = false;
  };
  auto probe_fits = [&](DecisionsPageCursor const& cursor) -> bool {
    message.set_next_index(static_cast<std::uint32_t>(cursor.next_index));
    message.set_next_option_index(static_cast<std::uint32_t>(cursor.next_option_index));
    message.set_next_field(cursor.next_field);
    message.set_next_byte_offset(static_cast<std::uint32_t>(cursor.next_byte_offset));
    message.set_has_more(cursor.has_more);
    std::optional<std::string> const serialized = serialize_ui_proto(message);
    return serialized.has_value() && serialized->size() <= clamped_max_bytes;
  };

  DecisionsPageCursor final_cursor{
      .next_index = start,
      .next_option_index = start_opt,
      .next_field = start_field,
      .next_byte_offset = start_byte_offset,
      .has_more = start < total,
  };

  struct DecisionChunkTarget {
    std::size_t decision_index = 0U;
    std::size_t option_index = 0U;
    std::size_t byte_offset = 0U;
  };

  auto stream_question_chunk = [&](discussion_wire::DiscussionUserDecisionEvent* const entry,
                                   DiscussionUserDecision const& dec,
                                   DecisionChunkTarget const& target) {
    std::size_t const idx = target.decision_index;
    std::size_t const offset = target.byte_offset;
    std::string const full_q = sanitize_utf8_wire_text(dec.question, dec.question.size());
    std::size_t const clamped_off = std::min(offset, full_q.size());
    entry->clear_recommendation();
    entry->clear_options();
    entry->clear_option_tokens();
    entry->set_option_start_index(0U);
    entry->set_total_options(static_cast<std::uint32_t>(dec.options.size()));
    entry->set_question_byte_offset(static_cast<std::uint32_t>(clamped_off));
    entry->set_question_total_bytes(static_cast<std::uint32_t>(full_q.size()));
    entry->set_recommendation_byte_offset(0U);
    entry->set_recommendation_total_bytes(0U);
    entry->set_option_byte_offset(0U);
    entry->set_option_total_bytes(0U);

    auto cursor_for_end = [&](std::size_t const end_off) -> DecisionsPageCursor {
      if (end_off < full_q.size()) {
        return {.next_index = idx,
                .next_option_index = 0U,
                .next_field = "question",
                .next_byte_offset = end_off,
                .has_more = true};
      }
      if (!dec.recommendation.empty()) {
        return {.next_index = idx,
                .next_option_index = 0U,
                .next_field = "recommendation",
                .next_byte_offset = 0U,
                .has_more = true};
      }
      if (!dec.options.empty()) {
        return {.next_index = idx,
                .next_option_index = 0U,
                .next_field = "option",
                .next_byte_offset = 0U,
                .has_more = true};
      }
      return {.next_index = idx + 1U,
              .next_option_index = 0U,
              .next_field = {},
              .next_byte_offset = 0U,
              .has_more = (idx + 1U) < total};
    };

    std::size_t const remaining = full_q.size() - clamped_off;
    std::size_t lo = 1U;
    std::size_t hi = std::max<std::size_t>(remaining, 1U);
    WireUtf8ChunkResult best = slice_utf8_chunk(full_q, {.offset = clamped_off, .max_len = 1U});
    while (lo <= hi && remaining > 0U) {
      std::size_t const mid = lo + ((hi - lo) / 2U);
      WireUtf8ChunkResult cand = slice_utf8_chunk(full_q, {.offset = clamped_off, .max_len = mid});
      entry->set_question(cand.text);
      entry->set_text_truncated(cand.end_offset < full_q.size() || !dec.recommendation.empty());
      entry->set_options_truncated(!dec.options.empty());
      if (probe_fits(cursor_for_end(cand.end_offset))) {
        best = std::move(cand);
        lo = mid + 1U;
      } else {
        if (mid == 1U) {
          break;
        }
        hi = mid - 1U;
      }
    }
    entry->set_question(best.text);
    entry->set_text_truncated(best.end_offset < full_q.size() || !dec.recommendation.empty());
    entry->set_options_truncated(!dec.options.empty());
    final_cursor = cursor_for_end(best.end_offset);
  };

  auto stream_recommendation_chunk = [&](discussion_wire::DiscussionUserDecisionEvent* const entry,
                                         DiscussionUserDecision const& dec,
                                         DecisionChunkTarget const& target) {
    std::size_t const idx = target.decision_index;
    std::size_t const offset = target.byte_offset;
    std::string const full_rec =
        sanitize_utf8_wire_text(dec.recommendation, dec.recommendation.size());
    std::size_t const clamped_off = std::min(offset, full_rec.size());
    entry->clear_question();
    entry->clear_options();
    entry->clear_option_tokens();
    entry->set_option_start_index(0U);
    entry->set_total_options(static_cast<std::uint32_t>(dec.options.size()));
    entry->set_question_byte_offset(0U);
    entry->set_question_total_bytes(0U);
    entry->set_recommendation_byte_offset(static_cast<std::uint32_t>(clamped_off));
    entry->set_recommendation_total_bytes(static_cast<std::uint32_t>(full_rec.size()));
    entry->set_option_byte_offset(0U);
    entry->set_option_total_bytes(0U);

    auto cursor_for_end = [&](std::size_t const end_off) -> DecisionsPageCursor {
      if (end_off < full_rec.size()) {
        return {.next_index = idx,
                .next_option_index = 0U,
                .next_field = "recommendation",
                .next_byte_offset = end_off,
                .has_more = true};
      }
      if (!dec.options.empty()) {
        return {.next_index = idx,
                .next_option_index = 0U,
                .next_field = "option",
                .next_byte_offset = 0U,
                .has_more = true};
      }
      return {.next_index = idx + 1U,
              .next_option_index = 0U,
              .next_field = {},
              .next_byte_offset = 0U,
              .has_more = (idx + 1U) < total};
    };

    std::size_t const remaining = full_rec.size() - clamped_off;
    std::size_t lo = 1U;
    std::size_t hi = std::max<std::size_t>(remaining, 1U);
    WireUtf8ChunkResult best = slice_utf8_chunk(full_rec, {.offset = clamped_off, .max_len = 1U});
    while (lo <= hi && remaining > 0U) {
      std::size_t const mid = lo + ((hi - lo) / 2U);
      WireUtf8ChunkResult cand =
          slice_utf8_chunk(full_rec, {.offset = clamped_off, .max_len = mid});
      entry->set_recommendation(cand.text);
      entry->set_text_truncated(cand.end_offset < full_rec.size());
      entry->set_options_truncated(!dec.options.empty());
      if (probe_fits(cursor_for_end(cand.end_offset))) {
        best = std::move(cand);
        lo = mid + 1U;
      } else {
        if (mid == 1U) {
          break;
        }
        hi = mid - 1U;
      }
    }
    entry->set_recommendation(best.text);
    entry->set_text_truncated(best.end_offset < full_rec.size());
    entry->set_options_truncated(!dec.options.empty());
    final_cursor = cursor_for_end(best.end_offset);
  };

  auto stream_option_chunk = [&](discussion_wire::DiscussionUserDecisionEvent* const entry,
                                 DiscussionUserDecision const& dec,
                                 DecisionChunkTarget const& target) {
    std::size_t const idx = target.decision_index;
    std::size_t const opt_idx = target.option_index;
    std::size_t const offset = target.byte_offset;
    entry->clear_question();
    entry->clear_recommendation();
    entry->set_text_truncated(false);
    entry->set_question_byte_offset(0U);
    entry->set_question_total_bytes(0U);
    entry->set_recommendation_byte_offset(0U);
    entry->set_recommendation_total_bytes(0U);

    std::size_t const total_opts = dec.options.size();
    if (opt_idx >= total_opts) {
      entry->clear_options();
      entry->clear_option_tokens();
      entry->set_option_start_index(static_cast<std::uint32_t>(total_opts));
      entry->set_total_options(static_cast<std::uint32_t>(total_opts));
      entry->set_options_truncated(false);
      final_cursor = {.next_index = idx + 1U,
                      .next_option_index = 0U,
                      .next_field = {},
                      .next_byte_offset = 0U,
                      .has_more = (idx + 1U) < total};
      return;
    }

    // First try packing >= 1 full untruncated options starting at opt_idx when offset == 0.
    if (offset == 0U) {
      std::size_t const remaining_opts = total_opts - opt_idx;
      auto can_fit_count = [&](std::size_t const count) -> bool {
        populate_options(entry, dec, opt_idx, count);
        bool const more_opts = (opt_idx + count) < total_opts;
        return probe_fits({
            .next_index = more_opts ? idx : (idx + 1U),
            .next_option_index = more_opts ? (opt_idx + count) : 0U,
            .next_field = {},
            .next_byte_offset = 0U,
            .has_more = more_opts || ((idx + 1U) < total),
        });
      };
      std::size_t lo = 1U;
      std::size_t hi = remaining_opts;
      std::size_t best_count = 0U;
      while (lo <= hi) {
        std::size_t const mid = lo + ((hi - lo) / 2U);
        if (can_fit_count(mid)) {
          best_count = mid;
          lo = mid + 1U;
        } else {
          hi = mid - 1U;
        }
      }
      if (best_count > 0U) {
        populate_options(entry, dec, opt_idx, best_count);
        bool const more_opts = (opt_idx + best_count) < total_opts;
        final_cursor = {.next_index = more_opts ? idx : (idx + 1U),
                        .next_option_index = more_opts ? (opt_idx + best_count) : 0U,
                        .next_field = {},
                        .next_byte_offset = 0U,
                        .has_more = more_opts || ((idx + 1U) < total)};
        return;
      }
    }

    // R7-H3: Single oversized legacy option — stream losslessly in UTF-8 chunks with exact
    // SHA-256 option_token of the full option so every byte is recoverable and selectable!
    std::string const full_opt =
        sanitize_utf8_wire_text(dec.options[opt_idx], dec.options[opt_idx].size());
    std::string const full_token = discussion_option_token(dec.options[opt_idx]);
    std::size_t const clamped_off = std::min(offset, full_opt.size());
    entry->clear_options();
    entry->clear_option_tokens();
    entry->add_options(std::string{});
    entry->add_option_tokens(full_token);
    entry->set_option_start_index(static_cast<std::uint32_t>(opt_idx));
    entry->set_total_options(static_cast<std::uint32_t>(total_opts));
    entry->set_option_byte_offset(static_cast<std::uint32_t>(clamped_off));
    entry->set_option_total_bytes(static_cast<std::uint32_t>(full_opt.size()));

    auto cursor_for_end = [&](std::size_t const end_off) -> DecisionsPageCursor {
      if (end_off < full_opt.size()) {
        return {.next_index = idx,
                .next_option_index = opt_idx,
                .next_field = "option",
                .next_byte_offset = end_off,
                .has_more = true};
      }
      if ((opt_idx + 1U) < total_opts) {
        return {.next_index = idx,
                .next_option_index = opt_idx + 1U,
                .next_field = {},
                .next_byte_offset = 0U,
                .has_more = true};
      }
      return {.next_index = idx + 1U,
              .next_option_index = 0U,
              .next_field = {},
              .next_byte_offset = 0U,
              .has_more = (idx + 1U) < total};
    };

    std::size_t const remaining = full_opt.size() - clamped_off;
    std::size_t lo = 1U;
    std::size_t hi = std::max<std::size_t>(remaining, 1U);
    WireUtf8ChunkResult best = slice_utf8_chunk(full_opt, {.offset = clamped_off, .max_len = 1U});
    while (lo <= hi && remaining > 0U) {
      std::size_t const mid = lo + ((hi - lo) / 2U);
      WireUtf8ChunkResult cand =
          slice_utf8_chunk(full_opt, {.offset = clamped_off, .max_len = mid});
      entry->set_options(0, cand.text);
      bool const more_opts = cand.end_offset < full_opt.size() || ((opt_idx + 1U) < total_opts);
      entry->set_options_truncated(more_opts);
      if (probe_fits(cursor_for_end(cand.end_offset))) {
        best = std::move(cand);
        lo = mid + 1U;
      } else {
        if (mid == 1U) {
          break;
        }
        hi = mid - 1U;
      }
    }
    entry->set_options(0, best.text);
    bool const more_opts = best.end_offset < full_opt.size() || ((opt_idx + 1U) < total_opts);
    entry->set_options_truncated(more_opts);
    final_cursor = cursor_for_end(best.end_offset);
  };

  for (std::size_t idx = start; idx < total && (idx - start) < clamped_count; ++idx) {
    DiscussionUserDecision const& dec = discussion.batched_user_decisions[idx];
    std::size_t const opt_begin = (idx == start) ? start_opt : 0U;
    std::size_t const total_opts = dec.options.size();
    std::size_t const remaining_opts = (opt_begin < total_opts) ? (total_opts - opt_begin) : 0U;

    discussion_wire::DiscussionUserDecisionEvent* const entry = message.add_decisions();
    entry->set_id(dec.id);

    if (idx == start && !start_field.empty()) {
      DecisionChunkTarget const target{
          .decision_index = idx,
          .option_index = opt_begin,
          .byte_offset = start_byte_offset,
      };
      if (start_field == "question") {
        stream_question_chunk(entry, dec, target);
      } else if (start_field == "recommendation") {
        stream_recommendation_chunk(entry, dec, target);
      } else {
        stream_option_chunk(entry, dec, target);
      }
      break;
    }

    if (opt_begin > 0U) {
      stream_option_chunk(entry, dec,
                          DecisionChunkTarget{
                              .decision_index = idx,
                              .option_index = opt_begin,
                              .byte_offset = 0U,
                          });
      break;
    }

    entry->set_question(sanitize_utf8_wire_text(dec.question, dec.question.size()));
    entry->set_recommendation(
        sanitize_utf8_wire_text(dec.recommendation, dec.recommendation.size()));
    entry->set_text_truncated(false);
    populate_options(entry, dec, 0U, remaining_opts);

    DecisionsPageCursor const next_dec_cursor{
        .next_index = idx + 1U,
        .next_option_index = 0U,
        .next_field = {},
        .next_byte_offset = 0U,
        .has_more = (idx + 1U) < total,
    };
    if (probe_fits(next_dec_cursor)) {
      final_cursor = next_dec_cursor;
      continue;
    }

    if (message.decisions_size() > 1) {
      message.mutable_decisions()->RemoveLast();
      break;
    }

    // Single decision exceeded clamped_max_bytes:
    // 1. Try full question + full recommendation + maximal full option slice.
    if (remaining_opts > 0U) {
      auto can_fit_count = [&](std::size_t const count) -> bool {
        populate_options(entry, dec, 0U, count);
        bool const more_opts = count < total_opts;
        return probe_fits({
            .next_index = more_opts ? idx : (idx + 1U),
            .next_option_index = more_opts ? count : 0U,
            .next_field = {},
            .next_byte_offset = 0U,
            .has_more = more_opts || ((idx + 1U) < total),
        });
      };
      std::size_t lo = 1U;
      std::size_t hi = remaining_opts;
      std::size_t best_count = 0U;
      while (lo <= hi) {
        std::size_t const mid = lo + ((hi - lo) / 2U);
        if (can_fit_count(mid)) {
          best_count = mid;
          lo = mid + 1U;
        } else {
          hi = mid - 1U;
        }
      }
      if (best_count > 0U) {
        populate_options(entry, dec, 0U, best_count);
        bool const more_opts = best_count < total_opts;
        final_cursor = {.next_index = more_opts ? idx : (idx + 1U),
                        .next_option_index = more_opts ? best_count : 0U,
                        .next_field = {},
                        .next_byte_offset = 0U,
                        .has_more = more_opts || ((idx + 1U) < total)};
        break;
      }
    }

    // 2. Try full question + full recommendation with empty options, then stream options next.
    populate_options(entry, dec, 0U, 0U);
    entry->set_options_truncated(total_opts > 0U);
    DecisionsPageCursor const header_only_cursor{
        .next_index = (total_opts > 0U) ? idx : (idx + 1U),
        .next_option_index = 0U,
        .next_field = (total_opts > 0U) ? std::string("option") : std::string{},
        .next_byte_offset = 0U,
        .has_more = (total_opts > 0U) || ((idx + 1U) < total),
    };
    if (probe_fits(header_only_cursor)) {
      final_cursor = header_only_cursor;
      break;
    }

    // 3. Try full question alone, then stream recommendation next.
    entry->clear_recommendation();
    entry->set_text_truncated(!dec.recommendation.empty());
    std::string question_only_next_field;
    if (!dec.recommendation.empty()) {
      question_only_next_field = "recommendation";
    } else if (total_opts > 0U) {
      question_only_next_field = "option";
    }
    DecisionsPageCursor const question_only_cursor{
        .next_index = (!dec.recommendation.empty() || total_opts > 0U) ? idx : (idx + 1U),
        .next_option_index = 0U,
        .next_field = std::move(question_only_next_field),
        .next_byte_offset = 0U,
        .has_more = !dec.recommendation.empty() || (total_opts > 0U) || ((idx + 1U) < total),
    };
    if (probe_fits(question_only_cursor)) {
      final_cursor = question_only_cursor;
      break;
    }

    // 4. Even question alone exceeded clamped_max_bytes: stream question chunks losslessly!
    stream_question_chunk(entry, dec,
                          DecisionChunkTarget{
                              .decision_index = idx,
                              .option_index = 0U,
                              .byte_offset = 0U,
                          });
    break;
  }

  message.set_next_index(static_cast<std::uint32_t>(final_cursor.next_index));
  message.set_next_option_index(static_cast<std::uint32_t>(final_cursor.next_option_index));
  message.set_next_field(final_cursor.next_field);
  message.set_next_byte_offset(static_cast<std::uint32_t>(final_cursor.next_byte_offset));
  message.set_has_more(final_cursor.has_more);
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_discussion_handoff_prompt_page_event(
    Discussion const& discussion, DiscussionHandoffPromptPageRequest const& request) {
  constexpr std::size_t MAX_REQUEST_ID_BYTES = 128U;
  std::size_t const clamped_max_bytes = std::max<std::size_t>(request.max_bytes, 1024U);

  discussion_wire::DiscussionHandoffPromptPageEvent message;
  message.set_event("discussionHandoffPromptPage");
  message.set_discussion_id(discussion.id.value());
  message.set_request_id(sanitize_utf8_wire_text(request.request_id, MAX_REQUEST_ID_BYTES));
  message.set_summary_revision(discussion.summary_revision);

  auto emit_stale = [&]() -> std::optional<std::string> {
    message.set_stale_revision(true);
    message.clear_chunk();
    message.set_byte_offset(0U);
    message.set_total_bytes(0U);
    message.set_has_more(false);
    message.set_next_byte_offset(0U);
    return serialize_ui_proto(message);
  };

  if (request.field != "approved" && request.field != "preview") {
    return emit_stale();
  }
  message.set_field(std::string(request.field));

  if (request.expected_summary_revision != discussion.summary_revision) {
    return emit_stale();
  }

  std::string raw_prompt;
  if (request.field == "approved") {
    if (!discussion.approved_handoff_prompt.has_value()) {
      return emit_stale();
    }
    raw_prompt = *discussion.approved_handoff_prompt;
  } else {
    raw_prompt = build_discussion_handoff_prompt(discussion);
  }
  std::string const full_text = sanitize_utf8_exact_wire_text(raw_prompt, raw_prompt.size());
  if (!is_valid_utf8_continuation_offset(full_text, request.from_byte_offset)) {
    return emit_stale();
  }

  message.set_stale_revision(false);
  message.set_byte_offset(static_cast<std::uint32_t>(request.from_byte_offset));
  message.set_total_bytes(static_cast<std::uint32_t>(full_text.size()));
  if (full_text.empty()) {
    message.set_chunk("");
    message.set_has_more(false);
    message.set_next_byte_offset(0U);
    return serialize_ui_proto(message);
  }

  std::size_t const remaining = full_text.size() - request.from_byte_offset;
  std::size_t lo = 1U;
  std::size_t hi = std::max<std::size_t>(remaining, 1U);
  WireUtf8ChunkResult best = slice_wire_utf8_chunk(
      full_text,
      {.offset = request.from_byte_offset, .max_len = 1U, .preserve_control_chars = true});
  while (lo <= hi && remaining > 0U) {
    std::size_t const mid = lo + ((hi - lo) / 2U);
    WireUtf8ChunkResult cand = slice_wire_utf8_chunk(
        full_text,
        {.offset = request.from_byte_offset, .max_len = mid, .preserve_control_chars = true});
    message.set_chunk(cand.text);
    message.set_has_more(cand.end_offset < full_text.size());
    message.set_next_byte_offset(static_cast<std::uint32_t>(cand.end_offset));
    std::optional<std::string> const serialized = serialize_ui_proto(message);
    if (serialized.has_value() && serialized->size() <= clamped_max_bytes) {
      best = std::move(cand);
      lo = mid + 1U;
    } else {
      if (mid == 1U) {
        break;
      }
      hi = mid - 1U;
    }
  }
  message.set_chunk(best.text);
  message.set_has_more(best.end_offset < full_text.size());
  message.set_next_byte_offset(static_cast<std::uint32_t>(best.end_offset));
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_discussion_transcript_page_event(
    DiscussionTranscriptPage const& page, std::string_view const request_id) {
  constexpr std::size_t MAX_REQUEST_ID_BYTES = 128U;
  constexpr std::size_t MAX_TRANSCRIPT_PAGE_WIRE_BYTES = static_cast<std::size_t>(60U) * 1024U;
  discussion_wire::DiscussionTranscriptPageEvent message;
  message.set_event("discussionTranscriptPage");
  message.set_discussion_id(page.discussion_id.value());
  message.set_request_id(sanitize_utf8_wire_text(request_id, MAX_REQUEST_ID_BYTES));
  message.set_total_turns(static_cast<std::uint32_t>(page.total_turns));
  message.set_from_index(static_cast<std::uint32_t>(page.from_index));
  message.set_from_prose_byte_offset(static_cast<std::uint32_t>(page.from_prose_byte_offset));
  message.set_from_aux_continuation(page.from_aux_continuation);
  message.set_from_aux_byte_offset(static_cast<std::uint32_t>(page.from_aux_byte_offset));
  message.set_next_index(static_cast<std::uint32_t>(page.next_index));
  message.set_next_prose_byte_offset(static_cast<std::uint32_t>(page.next_prose_byte_offset));
  message.set_next_aux_continuation(page.next_aux_continuation);
  message.set_next_aux_byte_offset(static_cast<std::uint32_t>(page.next_aux_byte_offset));
  message.set_has_more(page.has_more);

  for (DiscussionTranscriptPageTurn const& wrapped : page.turns) {
    DiscussionTurn const& turn = wrapped.turn;
    discussion_wire::DiscussionTranscriptTurnEvent* const out = message.add_turns();
    out->set_turn_number(turn.turn_number);
    out->set_burst_number(turn.burst_number);
    out->set_provider(std::string(agent_provider_wire_name(turn.provider)));
    out->set_provider_label(std::string(agent_provider_display_name(turn.provider)));
    out->set_role(std::string(discussion_role_wire_name(turn.role)));
    out->set_verdict(std::string(discussion_verdict_wire_name(turn.verdict)));
    out->set_hard_blocked(turn.hard_blocked);
    if (turn.hard_blocked) {
      out->set_hard_block_kind(
          std::string(discussion_hard_block_kind_wire_name(turn.hard_block_kind)));
    }
    if (turn.hard_block_reason.has_value()) {
      out->set_hard_block_reason(*turn.hard_block_reason);
    }
    out->set_prose(turn.prose);
    out->set_prose_byte_offset(static_cast<std::uint32_t>(wrapped.prose_byte_offset));
    out->set_prose_total_bytes(static_cast<std::uint32_t>(wrapped.prose_total_bytes));
    out->set_prose_truncated(wrapped.prose_truncated);
    if (!wrapped.aux_continuation.empty() || wrapped.aux_total_bytes > 0U) {
      out->set_aux_continuation(wrapped.aux_continuation);
      out->set_aux_byte_offset(static_cast<std::uint32_t>(wrapped.aux_byte_offset));
      out->set_aux_total_bytes(static_cast<std::uint32_t>(wrapped.aux_total_bytes));
    }
    if (turn.brief.has_value()) {
      out->set_brief(*turn.brief);
    }
    if (turn.disputed_decision.has_value()) {
      out->set_disputed_decision(*turn.disputed_decision);
    }
    if (turn.evidence.has_value()) {
      out->set_evidence(*turn.evidence);
    }
    if (turn.resolution_condition.has_value()) {
      out->set_resolution_condition(*turn.resolution_condition);
    }
    for (std::string const& ref : turn.refs) {
      out->add_refs(ref);
    }
    for (std::string const& assumption : turn.working_assumptions) {
      out->add_working_assumptions(assumption);
    }
    if (!turn.stderr_diagnostics.empty()) {
      out->set_stderr_diagnostics(
          sanitize_utf8_wire_text(turn.stderr_diagnostics, MAX_SINGLE_TRANSCRIPT_TURN_BYTES));
    }
    out->set_stderr_truncated(wrapped.stderr_truncated);
    out->set_diagnostics_truncated(wrapped.diagnostics_truncated);
    out->set_tool_denial_detected(turn.tool_denial_detected);
    out->set_created_at_ms(turn.created_at.milliseconds_since_epoch());
  }

  std::optional<std::string> serialized = serialize_ui_proto(message);
  if (!serialized.has_value() || serialized->size() <= MAX_TRANSCRIPT_PAGE_WIRE_BYTES) {
    return serialized;
  }

  // Final wire safety belt: if protobuf JSON escaping pushed a multi-turn or oversized-aux page
  // past 60 KiB, shed trailing turns (advancing next_index back) or compact aux fields so the
  // emitted frame strictly honors the 60 KiB wire cap while keeping prose & aux continuations
  // 100% lossless!
  while (message.turns_size() > 1 && serialized.has_value() &&
         serialized->size() > MAX_TRANSCRIPT_PAGE_WIRE_BYTES) {
    message.mutable_turns()->RemoveLast();
    message.set_next_index(static_cast<std::uint32_t>(
        page.from_index + static_cast<std::size_t>(message.turns_size())));
    message.set_next_prose_byte_offset(0U);
    message.set_next_aux_continuation(false);
    message.set_next_aux_byte_offset(0U);
    message.set_has_more(true);
    serialized = serialize_ui_proto(message);
  }
  if (!serialized.has_value() || serialized->size() <= MAX_TRANSCRIPT_PAGE_WIRE_BYTES) {
    return serialized;
  }
  if (message.turns_size() == 1) {
    auto* const only = message.mutable_turns(0);
    if (page.from_aux_continuation) {
      std::string aux = only->aux_continuation();
      while (aux.size() > 64U && serialized.has_value() &&
             serialized->size() > MAX_TRANSCRIPT_PAGE_WIRE_BYTES) {
        std::size_t cut = aux.size() / 2U;
        while (cut > 0U && (static_cast<unsigned char>(aux[cut]) & 0xC0U) == 0x80U) {
          --cut;
        }
        if (cut == 0U) {
          break;
        }
        aux.resize(cut);
        only->set_aux_continuation(aux);
        only->set_diagnostics_truncated(true);
        message.set_next_index(static_cast<std::uint32_t>(page.from_index));
        message.set_next_prose_byte_offset(0U);
        message.set_next_aux_continuation(true);
        message.set_next_aux_byte_offset(
            static_cast<std::uint32_t>(only->aux_byte_offset() + aux.size()));
        message.set_has_more(true);
        serialized = serialize_ui_proto(message);
      }
      return serialized;
    }

    bool cleared_inline_aux = false;
    if (only->has_brief() || only->has_disputed_decision() || only->has_evidence() ||
        only->has_resolution_condition() || only->has_hard_block_reason() ||
        only->refs_size() > 0 || only->working_assumptions_size() > 0) {
      only->set_diagnostics_truncated(true);
      cleared_inline_aux = true;
    }
    only->clear_brief();
    only->clear_disputed_decision();
    only->clear_evidence();
    only->clear_resolution_condition();
    only->clear_hard_block_reason();
    only->clear_refs();
    only->clear_working_assumptions();
    if (only->has_stderr_diagnostics()) {
      only->clear_stderr_diagnostics();
      only->set_stderr_truncated(true);
      cleared_inline_aux = true;
    }
    if (cleared_inline_aux && !only->prose_truncated()) {
      message.set_next_index(static_cast<std::uint32_t>(page.from_index));
      message.set_next_prose_byte_offset(0U);
      message.set_next_aux_continuation(true);
      message.set_next_aux_byte_offset(0U);
      message.set_has_more(true);
    }
    serialized = serialize_ui_proto(message);
    if (!serialized.has_value() || serialized->size() <= MAX_TRANSCRIPT_PAGE_WIRE_BYTES) {
      return serialized;
    }
    // Trim prose safely on a UTF-8 boundary and advance next_prose_byte_offset so continuation
    // remains 100% lossless!
    std::string prose = only->prose();
    while (prose.size() > 64U && serialized.has_value() &&
           serialized->size() > MAX_TRANSCRIPT_PAGE_WIRE_BYTES) {
      std::size_t cut = prose.size() / 2U;
      while (cut > 0U && (static_cast<unsigned char>(prose[cut]) & 0xC0U) == 0x80U) {
        --cut;
      }
      if (cut == 0U) {
        break;
      }
      prose.resize(cut);
      only->set_prose(prose);
      only->set_prose_truncated(true);
      message.set_next_index(static_cast<std::uint32_t>(page.from_index));
      message.set_next_prose_byte_offset(
          static_cast<std::uint32_t>(only->prose_byte_offset() + prose.size()));
      message.set_next_aux_continuation(false);
      message.set_next_aux_byte_offset(0U);
      message.set_has_more(true);
      serialized = serialize_ui_proto(message);
    }
  }
  return serialized;
}

std::optional<std::string> serialize_discussion_handoff_result_event(
    DiscussionHandoffResultEventInput const& input) {
  constexpr std::size_t MAX_REQUEST_ID_BYTES = 128U;
  discussion_wire::DiscussionHandoffResultEvent message;
  message.set_event("discussionHandoffResult");
  message.set_request_id(sanitize_utf8_wire_text(input.request_id, MAX_REQUEST_ID_BYTES));
  message.set_discussion_id(std::string(input.discussion_id));
  message.set_ok(input.ok);
  if (input.session_id.has_value() && !input.session_id->empty()) {
    message.set_session_id(std::string(*input.session_id));
  }
  if (input.error.has_value() && !input.error->empty()) {
    message.set_error(sanitize_utf8_wire_text(*input.error, 1024U));
  }
  return serialize_ui_proto(message);
}

std::optional<std::string> serialize_discussion_nudge_result_event(
    DiscussionNudgeResultEventInput const& input) {
  constexpr std::size_t MAX_REQUEST_ID_BYTES = 128U;
  discussion_wire::DiscussionNudgeResultEvent message;
  message.set_event("discussionNudgeResult");
  message.set_request_id(sanitize_utf8_wire_text(input.request_id, MAX_REQUEST_ID_BYTES));
  message.set_discussion_id(std::string(input.discussion_id));
  message.set_ok(input.ok);
  if (input.error.has_value() && !input.error->empty()) {
    message.set_error(sanitize_utf8_wire_text(*input.error, 1024U));
  }
  return serialize_ui_proto(message);
}

}  // namespace moe::parent
