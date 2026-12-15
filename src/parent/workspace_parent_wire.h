#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_manager.h"
#include "src/parent/pane/pane_id.h"
#include "src/parent/search/file_search_runner.h"
#include "src/parent/status/host_resources.h"
#include "src/parent/tray/tray_id.h"

namespace moe::parent {

struct QuotedPromptContext {
  std::string text;
  std::string source_label;
  std::string language;
};

struct BrowserClipboardActionPayload {
  std::string action;
  std::string text;
  std::string entry_id;
  std::string source;
  std::string provider;
  bool pick_tray = false;
};

struct BrowserFileSearchActionPayload {
  std::string action;
  std::string folder;
  std::string file_query;
  bool file_regex = false;
  std::string content_query;
  bool content_regex = false;
  std::string path;
  std::int32_t line = 0;
  bool force_new_pane = false;
  std::uint64_t search_id = 0U;
};

struct BrowserAgentActionPayload {
  std::string action;
  std::string provider;
  std::string session_id;
  std::string direction;
  bool confirmed = false;
  bool visible = false;
  std::string tray_key;
  std::vector<std::uint64_t> panes;
  bool pick_tray = false;
  std::string target_tray_key;
  std::string initial_prompt;
  std::string quoted_text;
  std::string quoted_source;
  std::string quoted_language;
  bool submit = false;
  std::string repository_root;
  std::string branch;
  std::string ledger_item_id;
  std::string nickname;
  std::uint64_t confirmation_generation = 0U;
};

struct BrowserLedgerPriorityScorePayload {
  std::string scorer;
  int score = 0;

  [[nodiscard]] bool operator==(BrowserLedgerPriorityScorePayload const&) const = default;
};

struct BrowserLedgerActionPayload {
  std::string action;
  std::string item_id;
  std::string title;
  std::string details;
  std::string repository_root;
  std::string suggested_branch;
  std::vector<std::string> tags;
  std::string status;
  std::string created_by;
  std::string dispatch_mode;
  std::string provider;
  std::string tray_mode;
  std::string target_tray_key;
  std::string branch;
  std::string initial_prompt;
  bool focus = true;
  std::string scorer;
  std::optional<int> score = std::nullopt;
  std::vector<BrowserLedgerPriorityScorePayload> priority_scores;
  std::vector<std::string> clear_priority_scores;
};

struct BrowserDiscussionSelectedOptionPayload {
  std::string decision_id;
  std::uint32_t option_index = 0U;
  std::string option_token;
};

struct BrowserDiscussionActionPayload {
  std::uint64_t summary_revision = 0U;
  std::uint64_t confirmation_generation = 0U;
  std::vector<std::string> participants;
  std::vector<std::string> answered_decision_ids;
  std::vector<BrowserDiscussionSelectedOptionPayload> selected_options;
  std::string action;
  std::string discussion_id;
  std::string topic;
  std::string workspace_path;
  std::string tray_key;
  std::string message;
  std::string provider;
  std::string prompt;
  std::string direction;
  std::string ledger_item_id;
  std::string request_id;
  std::string from_field;
  std::string checkpoint_id;
  std::string test_output;
  std::string mode;
  std::string manager_provider;
  std::optional<std::string> autopilot_implementer = std::nullopt;
  std::uint32_t from_index = 0U;
  std::uint32_t max_turns = 0U;
  std::uint32_t from_prose_byte_offset = 0U;
  std::uint32_t from_option_index = 0U;
  std::uint32_t from_aux_byte_offset = 0U;
  std::uint32_t from_byte_offset = 0U;
  std::uint32_t pass_number = 0U;
  bool confirmed = false;
  bool allow_replace_live_implementer = false;
  bool from_aux_continuation = false;
  std::optional<bool> autopilot = std::nullopt;
};

std::optional<BrowserClipboardActionPayload> parse_browser_clipboard_action(
    std::string_view payload);

std::optional<BrowserFileSearchActionPayload> parse_browser_file_search_action(
    std::string_view payload);

std::optional<BrowserAgentActionPayload> parse_browser_agent_action(std::string_view payload);

std::optional<BrowserLedgerActionPayload> parse_browser_ledger_action(std::string_view payload);

std::optional<BrowserDiscussionActionPayload> parse_browser_discussion_action(
    std::string_view payload);

std::optional<std::string> serialize_open_prompt_composer_event(
    AgentProvider provider, TrayId const& tray_id, QuotedPromptContext const& quoted,
    std::optional<std::string_view> tray_label = std::nullopt);

std::optional<std::string> serialize_open_existing_session_composer_event(
    AgentSession const& session, QuotedPromptContext const& quoted, bool resuming = false);

std::optional<std::string> serialize_file_search_results_event(FileSearchResponse const& response);

std::optional<std::string> serialize_file_search_preview_event(std::uint64_t preview_id,
                                                               FilePreviewResponse const& preview);

std::optional<std::string> serialize_selection_search_paste_event(std::string_view text);

std::optional<std::string> serialize_selection_search_edit_result_event(
    std::optional<std::string> const& edited_text);

std::optional<std::string> serialize_selection_search_history_event(
    std::vector<std::string> const& entries);

std::optional<std::string> serialize_selection_search_history_picked_event(std::string_view text);

std::optional<std::string> serialize_host_resources_event(HostResourcesStatus const& usage);

std::optional<std::string> serialize_pane_resized_event(std::string_view tray_key, PaneId pane_id,
                                                        base::TerminalSize size);

std::optional<std::string> serialize_clipboard_sync_payload(ClipboardEntry const& entry,
                                                            std::string_view source_label);

std::optional<std::string> serialize_open_ledger_dispatch_event(std::string_view item_id);

std::optional<std::string> serialize_open_discussion_event(
    DiscussionId const& discussion_id,
    std::optional<QuotedPromptContext> const& quoted = std::nullopt);

std::string discussion_option_token(std::string_view full_option_text);

std::optional<std::string> serialize_discussion_detail_event(
    Discussion const& discussion, std::optional<std::size_t> priority_rank = std::nullopt,
    bool has_live_implementer = false,
    std::size_t max_bytes = static_cast<std::size_t>(60U) * 1024U,
    std::optional<DiscussionLiveProgress> const& live_progress = std::nullopt);

std::optional<std::string> serialize_discussion_progress_event(
    Discussion const& discussion, DiscussionLiveProgress const& progress);

struct DiscussionDecisionsPageRequest {
  std::size_t from_index = 0U;
  std::size_t from_option_index = 0U;
  std::string_view from_field;
  std::size_t from_byte_offset = 0U;
  std::size_t max_decisions = 10U;
  std::string_view request_id;
  std::size_t max_bytes = static_cast<std::size_t>(60U) * 1024U;
  std::uint64_t expected_summary_revision = 0U;
};

std::optional<std::string> serialize_discussion_decisions_page_event(
    Discussion const& discussion, DiscussionDecisionsPageRequest const& request);

struct DiscussionHandoffPromptPageRequest {
  std::string_view field;
  std::size_t from_byte_offset = 0U;
  std::string_view request_id;
  std::size_t max_bytes = static_cast<std::size_t>(60U) * 1024U;
  std::uint64_t expected_summary_revision = 0U;
};

std::optional<std::string> serialize_discussion_handoff_prompt_page_event(
    Discussion const& discussion, DiscussionHandoffPromptPageRequest const& request);

std::optional<std::string> serialize_discussion_transcript_page_event(
    DiscussionTranscriptPage const& page, std::string_view request_id = {});

struct DiscussionHandoffResultEventInput {
  std::string_view request_id;
  std::string_view discussion_id;
  bool ok = false;
  std::optional<std::string_view> session_id = std::nullopt;
  std::optional<std::string_view> error = std::nullopt;
};

std::optional<std::string> serialize_discussion_handoff_result_event(
    DiscussionHandoffResultEventInput const& input);

struct DiscussionNudgeResultEventInput {
  std::string_view request_id;
  std::string_view discussion_id;
  bool ok = false;
  std::optional<std::string_view> error = std::nullopt;
};

std::optional<std::string> serialize_discussion_nudge_result_event(
    DiscussionNudgeResultEventInput const& input);

}  // namespace moe::parent
