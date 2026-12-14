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
      .action = proto.action(),
      .discussion_id = proto.discussion_id(),
      .topic = proto.topic(),
      .workspace_path = proto.workspace_path(),
      .tray_key = proto.tray_key(),
      .participants = {},
      .message = proto.message(),
      .answered_decision_ids = {},
      .summary_revision = proto.summary_revision(),
      .from_index = proto.from_index(),
      .max_turns = proto.max_turns(),
      .provider = proto.provider(),
      .prompt = proto.prompt(),
      .confirmed = proto.confirmed(),
      .direction = proto.direction(),
      .ledger_item_id = proto.ledger_item_id(),
      .confirmation_generation = proto.confirmation_generation(),
      .from_prose_byte_offset = proto.from_prose_byte_offset(),
      .request_id = proto.request_id(),
      .allow_replace_live_implementer = proto.allow_replace_live_implementer(),
      .selected_options = {},
      .from_option_index = proto.from_option_index(),
      .from_aux_continuation = proto.from_aux_continuation(),
      .from_aux_byte_offset = proto.from_aux_byte_offset(),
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

std::optional<std::string> serialize_open_discussion_event(DiscussionId const& discussion_id) {
  discussion_wire::OpenDiscussionEvent message;
  message.set_event("openDiscussion");
  message.set_discussion_id(discussion_id.value());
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
  return role == DiscussionTurnRole::PROPOSER ? "proposer" : "reviewer";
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
    bool const has_live_implementer, std::size_t const max_bytes) {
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
  for (AgentProvider const participant : discussion.participants) {
    discussion_wire::DiscussionParticipantEvent* const entry = out->add_participants();
    entry->set_wire(std::string(agent_provider_wire_name(participant)));
    entry->set_label(std::string(agent_provider_display_name(participant)));
  }
  if (discussion.active_turn_provider.has_value()) {
    out->set_active_turn_provider(
        std::string(agent_provider_wire_name(*discussion.active_turn_provider)));
    out->set_active_turn_provider_label(
        std::string(agent_provider_display_name(*discussion.active_turn_provider)));
  }
  if (discussion.active_turn_role.has_value()) {
    out->set_active_turn_role(std::string(discussion_role_wire_name(*discussion.active_turn_role)));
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
  if (discussion.approved_handoff_prompt.has_value()) {
    out->set_approved_handoff_prompt(*discussion.approved_handoff_prompt);
  }
  out->set_handoff_prompt_preview(sanitize_utf8_wire_text(
      build_discussion_handoff_prompt(discussion), MAX_DETAIL_HANDOFF_PREVIEW_BYTES));
  std::optional<std::string> const handoff_ineligible =
      discussion_handoff_ineligible_reason(discussion);
  out->set_handoff_eligible(!handoff_ineligible.has_value());
  if (handoff_ineligible.has_value()) {
    out->set_handoff_ineligible_reason(sanitize_utf8_wire_text(*handoff_ineligible, 512U));
  }
  out->set_has_live_implementer(has_live_implementer);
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

  // Pass 1: compact verbose previews & diagnostics while preserving actionable decisions & stances.
  out->set_summary_truncated(true);
  out->set_handoff_prompt_preview(sanitize_utf8_wire_text(out->handoff_prompt_preview(), 4096U));
  if (out->has_approved_handoff_prompt()) {
    out->set_approved_handoff_prompt(
        sanitize_utf8_wire_text(out->approved_handoff_prompt(), 4096U));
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
  out->set_handoff_prompt_preview(sanitize_utf8_wire_text(out->handoff_prompt_preview(), 2048U));
  if (out->has_approved_handoff_prompt()) {
    out->set_approved_handoff_prompt(
        sanitize_utf8_wire_text(out->approved_handoff_prompt(), 1024U));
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
  out->clear_approved_handoff_prompt();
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

  // Pass 4: middle-elide long decision options (preserving distinguishing suffixes and setting
  // options_truncated=true) while keeping option indices intact; drop excess decisions in O(log N)
  // with decisions_truncated=true if hundreds of decisions alone still exceed
  // max_detail_event_bytes.
  for (int i = 0; i < out->batched_user_decisions_size(); ++i) {
    auto* const dec = out->mutable_batched_user_decisions(i);
    dec->set_question(sanitize_utf8_wire_text(dec->question(), 256U));
    dec->set_recommendation(sanitize_utf8_wire_text(dec->recommendation(), 128U));
    bool opts_truncated = dec->options_truncated();
    for (int j = 0; j < dec->options_size(); ++j) {
      dec->set_options(j, middle_elide_utf8_wire_text(dec->options(j), 128U, opts_truncated));
    }
    dec->set_options_truncated(opts_truncated);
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

std::optional<std::string> serialize_discussion_decisions_page_event(
    Discussion const& discussion, DiscussionDecisionsPageRequest const& request) {
  constexpr std::size_t MAX_REQUEST_ID_BYTES = 128U;
  std::size_t const clamped_max_bytes = std::max<std::size_t>(request.max_bytes, 1024U);
  std::size_t const clamped_count =
      std::clamp<std::size_t>(request.max_decisions == 0U ? 10U : request.max_decisions, 1U, 20U);
  std::size_t const total = discussion.batched_user_decisions.size();
  std::size_t const start = std::min(request.from_index, total);
  std::size_t const start_opt =
      (start < total) ? std::min(request.from_option_index,
                                 discussion.batched_user_decisions[start].options.size())
                      : 0U;

  discussion_wire::DiscussionDecisionsPageEvent message;
  message.set_event("discussionDecisionsPage");
  message.set_discussion_id(discussion.id.value());
  message.set_request_id(sanitize_utf8_wire_text(request.request_id, MAX_REQUEST_ID_BYTES));
  message.set_total_decisions(static_cast<std::uint32_t>(total));
  message.set_from_index(static_cast<std::uint32_t>(start));
  message.set_from_option_index(static_cast<std::uint32_t>(start_opt));

  auto populate_options = [](discussion_wire::DiscussionUserDecisionEvent* const entry,
                             DiscussionUserDecision const& dec, std::size_t const opt_begin,
                             std::size_t const count) {
    entry->clear_options();
    entry->clear_option_tokens();
    entry->set_option_start_index(static_cast<std::uint32_t>(opt_begin));
    entry->set_total_options(static_cast<std::uint32_t>(dec.options.size()));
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
    bool has_more = false;
  };
  auto probe_fits = [&](DecisionsPageCursor const cursor) -> bool {
    message.set_next_index(static_cast<std::uint32_t>(cursor.next_index));
    message.set_next_option_index(static_cast<std::uint32_t>(cursor.next_option_index));
    message.set_has_more(cursor.has_more);
    std::optional<std::string> const serialized = serialize_ui_proto(message);
    return serialized.has_value() && serialized->size() <= clamped_max_bytes;
  };

  std::size_t next_idx = start;
  std::size_t next_opt_idx = start_opt;
  for (std::size_t idx = start; idx < total && (idx - start) < clamped_count; ++idx) {
    DiscussionUserDecision const& dec = discussion.batched_user_decisions[idx];
    std::size_t const opt_begin = (idx == start) ? start_opt : 0U;
    std::size_t const total_opts = dec.options.size();
    std::size_t const remaining_opts = (opt_begin < total_opts) ? (total_opts - opt_begin) : 0U;

    discussion_wire::DiscussionUserDecisionEvent* const entry = message.add_decisions();
    entry->set_id(dec.id);
    if (opt_begin == 0U) {
      entry->set_question(sanitize_utf8_wire_text(dec.question, dec.question.size()));
      entry->set_recommendation(
          sanitize_utf8_wire_text(dec.recommendation, dec.recommendation.size()));
    } else {
      entry->set_question(sanitize_utf8_wire_text(dec.question, 256U));
      entry->set_recommendation(sanitize_utf8_wire_text(dec.recommendation, 128U));
    }
    populate_options(entry, dec, opt_begin, remaining_opts);

    if (probe_fits(
            {.next_index = idx + 1U, .next_option_index = 0U, .has_more = (idx + 1U) < total})) {
      next_idx = idx + 1U;
      next_opt_idx = 0U;
      continue;
    }

    if (message.decisions_size() > 1) {
      message.mutable_decisions()->RemoveLast();
      break;
    }

    // R6-H4: Even a single decision exceeded clamped_max_bytes — paginate its FULL untruncated
    // options across pages via (from_option_index -> next_option_index) so every single original
    // choice and SHA-256 option_token remains 100% inspectable and selectable!
    if (remaining_opts > 0U) {
      auto can_fit_count = [&](std::size_t const count) -> bool {
        populate_options(entry, dec, opt_begin, count);
        bool const more_opts = (opt_begin + count) < total_opts;
        return probe_fits({
            .next_index = more_opts ? idx : (idx + 1U),
            .next_option_index = more_opts ? (opt_begin + count) : 0U,
            .has_more = more_opts || ((idx + 1U) < total),
        });
      };
      if (!can_fit_count(1U)) {
        entry->set_question(sanitize_utf8_wire_text(dec.question, 1024U));
        entry->set_recommendation(sanitize_utf8_wire_text(dec.recommendation, 512U));
      }
      if (!can_fit_count(1U)) {
        entry->set_question(sanitize_utf8_wire_text(dec.question, 128U));
        entry->set_recommendation(sanitize_utf8_wire_text(dec.recommendation, 64U));
      }
      if (!can_fit_count(1U)) {
        entry->clear_question();
        entry->clear_recommendation();
      }

      std::size_t lo = 1U;
      std::size_t hi = remaining_opts;
      std::size_t best = 0U;
      while (lo <= hi) {
        std::size_t const mid = lo + ((hi - lo) / 2U);
        if (can_fit_count(mid)) {
          best = mid;
          lo = mid + 1U;
        } else {
          hi = mid - 1U;
        }
      }

      if (best > 0U) {
        populate_options(entry, dec, opt_begin, best);
        bool const more_opts = (opt_begin + best) < total_opts;
        next_idx = more_opts ? idx : (idx + 1U);
        next_opt_idx = more_opts ? (opt_begin + best) : 0U;
        break;
      }

      // Extreme pathological fallback: even a single individual option exceeded clamped_max_bytes.
      // Middle-elide that 1 option's display text while preserving its exact full SHA-256 token
      // and strictly advancing opt_begin by 1 so pagination always terminates.
      populate_options(entry, dec, opt_begin, 1U);
      std::size_t opt_cap = 2048U;
      bool const more_opts = (opt_begin + 1U) < total_opts;
      DecisionsPageCursor const single_cursor{
          .next_index = more_opts ? idx : (idx + 1U),
          .next_option_index = more_opts ? (opt_begin + 1U) : 0U,
          .has_more = more_opts || ((idx + 1U) < total),
      };
      while (opt_cap >= 32U && !probe_fits(single_cursor)) {
        bool truncated = false;
        entry->set_options(0,
                           middle_elide_utf8_wire_text(dec.options[opt_begin], opt_cap, truncated));
        entry->set_options_truncated(true);
        opt_cap /= 2U;
      }
      if (!probe_fits(single_cursor)) {
        entry->set_options(0, sanitize_utf8_wire_text(dec.options[opt_begin], 16U));
        entry->set_options_truncated(true);
      }
      next_idx = single_cursor.next_index;
      next_opt_idx = single_cursor.next_option_index;
      break;
    }

    // Zero options but huge question/recommendation alone exceeded clamped_max_bytes.
    entry->set_question(sanitize_utf8_wire_text(dec.question, 1024U));
    entry->set_recommendation(sanitize_utf8_wire_text(dec.recommendation, 512U));
    DecisionsPageCursor const done_cursor{
        .next_index = idx + 1U,
        .next_option_index = 0U,
        .has_more = (idx + 1U) < total,
    };
    if (!probe_fits(done_cursor)) {
      entry->set_question(sanitize_utf8_wire_text(dec.question, 128U));
      entry->set_recommendation(sanitize_utf8_wire_text(dec.recommendation, 64U));
    }
    if (!probe_fits(done_cursor)) {
      entry->clear_question();
      entry->clear_recommendation();
    }
    next_idx = idx + 1U;
    next_opt_idx = 0U;
    break;
  }

  message.set_next_index(static_cast<std::uint32_t>(next_idx));
  message.set_next_option_index(static_cast<std::uint32_t>(next_opt_idx));
  message.set_has_more(next_opt_idx > 0U || next_idx < total);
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
