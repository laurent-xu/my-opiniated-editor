#include "src/parent/workspace_parent_wire.h"

#include <google/protobuf/json/json.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_wire.pb.h"

namespace moe::parent {
namespace {

TEST(WorkspaceParentWireTest, ParsesBrowserActionsAndIgnoresUnknownFields) {
  std::optional<BrowserClipboardActionPayload> const clip = parse_browser_clipboard_action(
      R"({"action":"quoteToAgent","entryId":"entry-1","provider":"codex","pickTray":true,"extra":1})");
  if (!clip.has_value()) {
    FAIL() << "expected clipboard action to parse";
    return;
  }
  EXPECT_EQ(clip->action, "quoteToAgent");
  EXPECT_EQ(clip->entry_id, "entry-1");
  EXPECT_EQ(clip->provider, "codex");
  EXPECT_TRUE(clip->pick_tray);

  std::optional<BrowserFileSearchActionPayload> const search = parse_browser_file_search_action(
      R"({"action":"openFile","path":"src/main.cc","line":42,"forceNewPane":true,"searchId":7,"unused":"x"})");
  if (!search.has_value()) {
    FAIL() << "expected file search action to parse";
    return;
  }
  EXPECT_EQ(search->action, "openFile");
  EXPECT_EQ(search->path, "src/main.cc");
  EXPECT_EQ(search->line, 42);
  EXPECT_TRUE(search->force_new_pane);
  EXPECT_EQ(search->search_id, 7U);

  std::optional<BrowserAgentActionPayload> const agent = parse_browser_agent_action(
      R"({"action":"visibility","visible":true,"trayKey":"anonymous:1","panes":[1,2],"submit":true,"extra":false})");
  if (!agent.has_value()) {
    FAIL() << "expected agent action to parse";
    return;
  }
  EXPECT_EQ(agent->action, "visibility");
  EXPECT_TRUE(agent->visible);
  EXPECT_EQ(agent->tray_key, "anonymous:1");
  EXPECT_EQ(agent->panes, (std::vector<std::uint64_t>{1U, 2U}));
  EXPECT_TRUE(agent->submit);

  std::optional<BrowserAgentActionPayload> const create_tray = parse_browser_agent_action(
      R"({"action":"createTray","repositoryRoot":"/tmp/repo","branch":"feat/mobile","provider":"claude","initialPrompt":"hello","ledgerItemId":"ldg-7"})");
  if (!create_tray.has_value()) {
    FAIL() << "expected createTray action to parse";
    return;
  }
  EXPECT_EQ(create_tray->action, "createTray");
  EXPECT_EQ(create_tray->repository_root, "/tmp/repo");
  EXPECT_EQ(create_tray->branch, "feat/mobile");
  EXPECT_EQ(create_tray->provider, "claude");
  EXPECT_EQ(create_tray->initial_prompt, "hello");
  EXPECT_EQ(create_tray->ledger_item_id, "ldg-7");

  std::optional<BrowserAgentActionPayload> const set_nickname = parse_browser_agent_action(
      R"({"action":"setRepositoryNickname","repositoryRoot":"/tmp/repo","nickname":"moe"})");
  if (!set_nickname.has_value()) {
    FAIL() << "expected setRepositoryNickname action to parse";
    return;
  }
  EXPECT_EQ(set_nickname->action, "setRepositoryNickname");
  EXPECT_EQ(set_nickname->repository_root, "/tmp/repo");
  EXPECT_EQ(set_nickname->nickname, "moe");

  std::optional<BrowserLedgerActionPayload> const ledger = parse_browser_ledger_action(
      R"({"action":"dispatch","itemId":"ldg-3","dispatchMode":"single","provider":"codex","trayMode":"new","repositoryRoot":"/tmp/repo","branch":"feat/idea","initialPrompt":"Build it","tags":["ui","cli"],"focus":true,"unknownField":123})");
  if (!ledger.has_value()) {
    FAIL() << "expected ledger action to parse";
    return;
  }
  EXPECT_EQ(ledger->action, "dispatch");
  EXPECT_EQ(ledger->item_id, "ldg-3");
  EXPECT_EQ(ledger->dispatch_mode, "single");
  EXPECT_EQ(ledger->provider, "codex");
  EXPECT_EQ(ledger->tray_mode, "new");
  EXPECT_EQ(ledger->repository_root, "/tmp/repo");
  EXPECT_EQ(ledger->branch, "feat/idea");
  EXPECT_EQ(ledger->initial_prompt, "Build it");
  EXPECT_EQ(ledger->tags, (std::vector<std::string>{"ui", "cli"}));
  EXPECT_TRUE(ledger->focus);

  std::optional<BrowserLedgerActionPayload> const set_score = parse_browser_ledger_action(
      R"({"action":"setScore","itemId":"ldg-3","scorer":"human","score":0})");
  if (!set_score.has_value()) {
    FAIL() << "expected setScore ledger action to parse";
    return;
  }
  EXPECT_EQ(set_score->action, "setScore");
  EXPECT_EQ(set_score->item_id, "ldg-3");
  EXPECT_EQ(set_score->scorer, "human");
  EXPECT_EQ(set_score->score, std::optional<int>(0));

  std::optional<BrowserLedgerActionPayload> const update_scores = parse_browser_ledger_action(
      R"({"action":"update","itemId":"ldg-3","priorityScores":[{"scorer":"human","score":85},{"scorer":"gpt-5.4","score":70}],"clearScorers":["claude-opus-4-6"]})");
  if (!update_scores.has_value()) {
    FAIL() << "expected update ledger scores action to parse";
    return;
  }
  EXPECT_FALSE(update_scores->score.has_value());
  ASSERT_EQ(update_scores->priority_scores.size(), 2U);
  EXPECT_EQ(update_scores->priority_scores[0],
            (BrowserLedgerPriorityScorePayload{.scorer = "human", .score = 85}));
  EXPECT_EQ(update_scores->priority_scores[1],
            (BrowserLedgerPriorityScorePayload{.scorer = "gpt-5.4", .score = 70}));
  EXPECT_EQ(update_scores->clear_priority_scores, (std::vector<std::string>{"claude-opus-4-6"}));

  EXPECT_FALSE(parse_browser_clipboard_action("{invalid").has_value());
  EXPECT_FALSE(parse_browser_file_search_action("{invalid").has_value());
  EXPECT_FALSE(parse_browser_agent_action("{invalid").has_value());
  EXPECT_FALSE(parse_browser_ledger_action("{invalid").has_value());
  EXPECT_FALSE(parse_browser_discussion_action("{invalid").has_value());

  std::optional<BrowserDiscussionActionPayload> const disc = parse_browser_discussion_action(
      R"({"action":"nudge","discussionId":"disc-1","message":"Keep simple","answeredDecisionIds":["u1"],"summaryRevision":7,"fromIndex":2,"fromProseByteOffset":512,"requestId":"req-9","confirmationGeneration":4,"allowReplaceLiveImplementer":true,"maxTurns":5,"participants":["antigravity","codex"],"extra":true})");
  if (!disc.has_value()) {
    FAIL() << "expected discussion action to parse";
    return;
  }
  EXPECT_EQ(disc->action, "nudge");
  EXPECT_EQ(disc->discussion_id, "disc-1");
  EXPECT_EQ(disc->message, "Keep simple");
  EXPECT_EQ(disc->answered_decision_ids, (std::vector<std::string>{"u1"}));
  EXPECT_EQ(disc->summary_revision, 7U);
  EXPECT_EQ(disc->from_index, 2U);
  EXPECT_EQ(disc->from_prose_byte_offset, 512U);
  EXPECT_EQ(disc->request_id, "req-9");
  EXPECT_EQ(disc->confirmation_generation, 4U);
  EXPECT_TRUE(disc->allow_replace_live_implementer);
  EXPECT_EQ(disc->max_turns, 5U);
  EXPECT_EQ(disc->participants, (std::vector<std::string>{"antigravity", "codex"}));
}

TEST(WorkspaceParentWireTest, SerializesSelectionSearchPasteTruncatingOnUtf8Boundary) {
  std::string text(4095U, 'a');
  text.append("\xC3\xA9");  // 2-byte UTF-8 character straddling byte 4096.

  std::optional<std::string> const json = serialize_selection_search_paste_event(text);
  if (!json.has_value()) {
    FAIL() << "expected selection search paste event JSON";
    return;
  }
  EXPECT_NE(json->find("\"event\":\"selectionSearchPaste\""), std::string::npos);
  EXPECT_EQ(json->find("\xC3"), std::string::npos);
}

TEST(WorkspaceParentWireTest, SerializesClipboardSyncPayload) {
  ClipboardEntry const entry{
      .metadata =
          ClipboardEntryMetadata{
              .id = ClipboardEntryId("clip-1"),
              .sequence = 3U,
              .tier = ClipboardTier::SHORT,
              .source = ClipboardSource::EDITOR,
              .updated_at_ms = 0,
              .byte_size = 5U,
              .sha256_hex = "abc123",
              .preview_line = "hello",
              .inline_text = std::nullopt,
          },
      .text = "hello",
  };

  std::optional<std::string> const json = serialize_clipboard_sync_payload(entry, "editor");
  if (!json.has_value()) {
    FAIL() << "expected clipboard sync JSON";
    return;
  }
  EXPECT_NE(json->find("\"entryId\":\"clip-1\""), std::string::npos);
  EXPECT_NE(json->find("\"source\":\"editor\""), std::string::npos);
  EXPECT_NE(json->find("\"text\":\"hello\""), std::string::npos);
}

TEST(WorkspaceParentWireTest, SerializesHostResourcesEventWithOptionalFields) {
  EXPECT_FALSE(serialize_host_resources_event(HostResourcesStatus{}).has_value());

  std::optional<std::string> const memory_only = serialize_host_resources_event(HostResourcesStatus{
      .cpu_percent = std::nullopt,
      .memory_percent = UsagePercent::from_int(48),
  });
  if (!memory_only.has_value()) {
    FAIL() << "expected memory-only host resources event JSON";
    return;
  }
  EXPECT_NE(memory_only->find("\"event\":\"hostResources\""), std::string::npos);
  EXPECT_EQ(memory_only->find("\"cpuPercent\""), std::string::npos);
  EXPECT_NE(memory_only->find("\"memoryPercent\":48"), std::string::npos);

  std::optional<std::string> const both = serialize_host_resources_event(HostResourcesStatus{
      .cpu_percent = UsagePercent::from_int(22),
      .memory_percent = UsagePercent::from_int(61),
  });
  if (!both.has_value()) {
    FAIL() << "expected full host resources event JSON";
    return;
  }
  EXPECT_NE(both->find("\"event\":\"hostResources\""), std::string::npos);
  EXPECT_NE(both->find("\"cpuPercent\":22"), std::string::npos);
  EXPECT_NE(both->find("\"memoryPercent\":61"), std::string::npos);
}

TEST(WorkspaceParentWireTest, SerializesPaneResizedEvent) {
  std::optional<PaneId> const pane_id = PaneId::from_value(3U);
  if (!pane_id.has_value()) {
    FAIL() << "expected valid pane id";
    return;
  }
  EXPECT_FALSE(serialize_pane_resized_event("", *pane_id, {.rows = 30, .cols = 44}).has_value());
  EXPECT_FALSE(
      serialize_pane_resized_event("anonymous:1", *pane_id, {.rows = 0, .cols = 44}).has_value());
  EXPECT_FALSE(
      serialize_pane_resized_event("anonymous:1", *pane_id, {.rows = 30, .cols = 0}).has_value());

  std::optional<std::string> const json =
      serialize_pane_resized_event("anonymous:1", *pane_id, {.rows = 30, .cols = 44});
  if (!json.has_value()) {
    FAIL() << "expected pane resized event JSON";
    return;
  }
  EXPECT_NE(json->find("\"event\":\"paneResized\""), std::string::npos);
  EXPECT_NE(json->find("\"trayKey\":\"anonymous:1\""), std::string::npos);
  EXPECT_NE(json->find("\"paneId\":\"3\""), std::string::npos);
  EXPECT_NE(json->find("\"rows\":30"), std::string::npos);
  EXPECT_NE(json->find("\"cols\":44"), std::string::npos);
}

TEST(WorkspaceParentWireTest, SerializesOpenLedgerDispatchEvent) {
  EXPECT_FALSE(serialize_open_ledger_dispatch_event("").has_value());
  std::optional<std::string> const json = serialize_open_ledger_dispatch_event("ldg-42");
  if (!json.has_value()) {
    FAIL() << "expected open ledger dispatch event JSON";
    return;
  }
  EXPECT_NE(json->find("\"event\":\"openLedgerDispatch\""), std::string::npos);
  EXPECT_NE(json->find("\"itemId\":\"ldg-42\""), std::string::npos);
}

TEST(WorkspaceParentWireTest, SerializesDiscussionDetailAndTranscriptSanitizingRawStderr) {
  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-9"),
          .topic = "Non-git external workspace",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "notes",
                  .workspace_path = "/tmp/notes",
                  .is_git_repository = false,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));
  disc.current_brief = "Keep state outside project.";
  disc.resolution_status = DiscussionResolutionStatus::VERIFIED;
  disc.state = AgentSessionState::UNREAD_FINISHED;
  disc.burst_in_progress = false;
  disc.last_failure_diagnostics = std::string("bad stderr \xff\xfe tail");
  for (std::uint32_t seq = 1U; seq <= 25U; ++seq) {
    disc.nudges.push_back(DiscussionUserNudge{
        .sequence = seq,
        .message = "Nudge " + std::to_string(seq),
        .answered_decision_ids = {},
        .created_at = DiscussionTimestamp(1000 + seq),
        .addressed = true,
    });
  }
  DiscussionTurn turn;
  turn.turn_number = 1U;
  turn.burst_number = 1U;
  turn.provider = AgentProvider::ANTIGRAVITY;
  turn.role = DiscussionTurnRole::PROPOSER;
  turn.verdict = DiscussionTurnVerdict::PROPOSAL;
  turn.prose = "Proposal prose";
  turn.stderr_diagnostics = std::string("raw \xff err");
  turn.created_at = DiscussionTimestamp(1234);
  disc.turns.push_back(std::move(turn));

  std::optional<std::string> const open_json = serialize_open_discussion_event(disc.id);
  if (!open_json.has_value()) {
    FAIL() << "expected open discussion event JSON";
    return;
  }
  EXPECT_NE(open_json->find("\"event\":\"openDiscussion\""), std::string::npos);
  EXPECT_NE(open_json->find("\"discussionId\":\"disc-9\""), std::string::npos);
  EXPECT_EQ(open_json->find("\"quotedText\""), std::string::npos);

  QuotedPromptContext const quoted{
      .text = "int add(int a, int b) { return a + b; }",
      .source_label = "src/math.cc:12",
      .language = "cpp",
  };
  std::optional<std::string> const quoted_open_json =
      serialize_open_discussion_event(disc.id, quoted);
  if (!quoted_open_json.has_value()) {
    FAIL() << "expected quoted open discussion event JSON";
    return;
  }
  EXPECT_NE(quoted_open_json->find("\"quotedText\":\"int add(int a, int b) { return a + b; }\""),
            std::string::npos);
  EXPECT_NE(quoted_open_json->find("\"quotedSource\":\"src/math.cc:12\""), std::string::npos);
  EXPECT_NE(quoted_open_json->find("\"quotedLanguage\":\"cpp\""), std::string::npos);

  // Oversized quoted payloads truncate cleanly at a UTF-8 boundary under 16 KiB.
  std::string huge_quote;
  for (int i = 0; i < 6000; ++i) {
    huge_quote.append("\xC3\xA9\xC3\xA9");
  }
  std::optional<std::string> const capped_open_json = serialize_open_discussion_event(
      disc.id,
      QuotedPromptContext{.text = huge_quote, .source_label = "big.txt:1", .language = ""});
  if (!capped_open_json.has_value()) {
    FAIL() << "expected capped quoted open discussion event JSON";
    return;
  }
  EXPECT_LT(capped_open_json->size(), static_cast<std::size_t>(18U) * 1024U);

  std::optional<std::string> const detail_json =
      serialize_discussion_detail_event(disc, 1U, /*has_live_implementer=*/true);
  if (!detail_json.has_value()) {
    FAIL() << "expected discussion detail event JSON";
    return;
  }
  EXPECT_NE(detail_json->find("\"event\":\"discussionDetail\""), std::string::npos);
  EXPECT_NE(detail_json->find("\"handoffPromptPreview\""), std::string::npos);
  EXPECT_NE(detail_json->find("\"handoffEligible\":true"), std::string::npos);
  EXPECT_NE(detail_json->find("\"hasLiveImplementer\":true"), std::string::npos);
  EXPECT_NE(detail_json->find("\"totalNudges\":25"), std::string::npos);
  EXPECT_EQ(detail_json->find("\"Nudge 1\""), std::string::npos);
  EXPECT_NE(detail_json->find("\"Nudge 25\""), std::string::npos);
  EXPECT_NE(detail_json->find("\"priorityRank\":1"), std::string::npos);

  DiscussionTranscriptPage const page = slice_discussion_transcript(disc);
  std::optional<std::string> const page_json =
      serialize_discussion_transcript_page_event(page, "req-42");
  if (!page_json.has_value()) {
    FAIL() << "expected discussion transcript page event JSON";
    return;
  }
  EXPECT_NE(page_json->find("\"event\":\"discussionTranscriptPage\""), std::string::npos);
  EXPECT_NE(page_json->find("\"requestId\":\"req-42\""), std::string::npos);
  EXPECT_NE(page_json->find("\"proseTotalBytes\":14"), std::string::npos);
  EXPECT_NE(page_json->find("\"prose\":\"Proposal prose\""), std::string::npos);

  // R3-M2: Oversized discussion detail with 100 KiB status_detail + 40 large points MUST stay
  // strictly <= 60 KiB, set summaryTruncated=true, AND preserve actionable batched_user_decisions!
  disc.status_detail = std::string(100000U, 'S');
  disc.current_brief = std::string(40000U, 'B');
  disc.approved_handoff_prompt = std::string(40000U, 'A');
  disc.batched_user_decisions = {
      DiscussionUserDecision{
          .id = "u1",
          .question = "Keep actionable choice?",
          .options = {"Yes", "No"},
          .recommendation = "Yes",
          .raised_at_nudge_sequence = 0U,
      },
      DiscussionUserDecision{
          .id = "u2",
          .question = "Second actionable choice?",
          .options = {"Alpha", "Beta"},
          .recommendation = "Alpha",
          .raised_at_nudge_sequence = 0U,
      },
  };
  for (int i = 0; i < 40; ++i) {
    disc.current_points.push_back(DiscussionDecisionPoint{
        .id = DecisionPointId("p" + std::to_string(i)),
        .revision = 1U,
        .title = std::string(500U, 'T'),
        .recommendation = std::string(1500U, 'R'),
        .raised_by = AgentProvider::ANTIGRAVITY,
    });
  }
  std::optional<std::string> const bounded_detail =
      serialize_discussion_detail_event(disc, 1U, false);
  if (!bounded_detail.has_value()) {
    FAIL() << "expected bounded discussion detail JSON";
    return;
  }
  EXPECT_LE(bounded_detail->size(), static_cast<std::size_t>(60U) * 1024U);
  EXPECT_NE(bounded_detail->find("\"summaryTruncated\":true"), std::string::npos);
  EXPECT_NE(bounded_detail->find("\"id\":\"u1\""), std::string::npos);
  EXPECT_NE(bounded_detail->find("\"id\":\"u2\""), std::string::npos);

  // R3-M1 + R4-M1: 20,000 '<' chars expand 6x (\u003c) in protobuf JSON + oversized aux metadata
  // + worst-case 128-byte '<'-only requestId: EVERY serialized wire frame MUST stay <= 60 KiB,
  // and reassembly MUST drive pagination strictly from the DESERIALIZED WIRE envelope fields!
  DiscussionTurn angle_turn;
  angle_turn.turn_number = 2U;
  angle_turn.burst_number = 1U;
  angle_turn.provider = AgentProvider::CODEX;
  angle_turn.role = DiscussionTurnRole::REVIEWER;
  angle_turn.verdict = DiscussionTurnVerdict::PUSHBACK;
  angle_turn.prose = std::string(20000U, '<');
  angle_turn.brief = std::string(20000U, '>');
  angle_turn.evidence = std::string(20000U, '&');
  angle_turn.stderr_diagnostics = std::string(20000U, '<');
  disc.turns.push_back(std::move(angle_turn));

  std::string const worst_case_req_id = std::string(128U, '<') + std::string(500U, 'q');
  std::size_t const req_id_overhead = std::min<std::size_t>(worst_case_req_id.size(), 128U) * 6U;
  std::string reassembled_angles;
  std::string reassembled_aux;
  std::size_t cur_index = 1U;
  std::size_t cur_offset = 0U;
  bool cur_aux = false;
  std::size_t cur_aux_offset = 0U;
  std::size_t page_count = 0U;
  bool saw_diagnostics_truncated = false;
  while (page_count < 64U) {
    DiscussionTranscriptPage const p =
        slice_discussion_transcript(disc, DiscussionTranscriptPageRequest{
                                              .from_index = cur_index,
                                              .from_prose_byte_offset = cur_offset,
                                              .from_aux_continuation = cur_aux,
                                              .from_aux_byte_offset = cur_aux_offset,
                                              .max_turns = 5U,
                                              .max_bytes = static_cast<std::size_t>(48U) * 1024U,
                                              .extra_envelope_bytes = req_id_overhead,
                                          });
    std::optional<std::string> const bounded_page =
        serialize_discussion_transcript_page_event(p, worst_case_req_id);
    if (!bounded_page.has_value()) {
      FAIL() << "expected bounded transcript page JSON";
      return;
    }
    EXPECT_LE(bounded_page->size(), static_cast<std::size_t>(48U) * 1024U);
    discussion_wire::DiscussionTranscriptPageEvent wire_page;
    absl::Status const parse_status =
        google::protobuf::json::JsonStringToMessage(*bounded_page, &wire_page);
    ASSERT_TRUE(parse_status.ok()) << parse_status.message();
    EXPECT_EQ(wire_page.request_id(), std::string(128U, '<'));
    ASSERT_EQ(wire_page.turns_size(), 1);
    if (wire_page.turns(0).diagnostics_truncated()) {
      saw_diagnostics_truncated = true;
    }
    reassembled_angles.append(wire_page.turns(0).prose());
    reassembled_aux.append(wire_page.turns(0).aux_continuation());
    ++page_count;
    if (!wire_page.has_more()) {
      break;
    }
    cur_index = wire_page.next_index();
    cur_offset = wire_page.next_prose_byte_offset();
    cur_aux = wire_page.next_aux_continuation();
    cur_aux_offset = wire_page.next_aux_byte_offset();
  }
  EXPECT_GT(page_count, 2U);
  EXPECT_TRUE(saw_diagnostics_truncated);
  EXPECT_EQ(reassembled_angles, std::string(20000U, '<'));
  EXPECT_NE(reassembled_aux.find(std::string(20000U, '>')), std::string::npos);
  EXPECT_NE(reassembled_aux.find(std::string(20000U, '&')), std::string::npos);
  EXPECT_NE(reassembled_aux.find(std::string(20000U, '<')), std::string::npos);

  // R5-M1: Truncating an earlier optional field (brief) followed by a short later field (evidence)
  // MUST NOT reset diagnostics_truncated back to false!
  DiscussionTurn mixed_turn;
  mixed_turn.turn_number = 3U;
  mixed_turn.burst_number = 1U;
  mixed_turn.provider = AgentProvider::CODEX;
  mixed_turn.role = DiscussionTurnRole::REVIEWER;
  mixed_turn.verdict = DiscussionTurnVerdict::PUSHBACK;
  mixed_turn.prose = "Short prose";
  mixed_turn.brief = std::string(12000U, 'B');
  mixed_turn.evidence = "short-evidence";
  mixed_turn.stderr_diagnostics.clear();
  disc.turns.push_back(std::move(mixed_turn));
  DiscussionTranscriptPage const mixed_page =
      slice_discussion_transcript(disc, DiscussionTranscriptPageRequest{
                                            .from_index = 2U,
                                            .max_turns = 1U,
                                            .max_bytes = static_cast<std::size_t>(48U) * 1024U,
                                        });
  ASSERT_EQ(mixed_page.turns.size(), 1U);
  EXPECT_TRUE(mixed_page.turns[0].diagnostics_truncated);
  EXPECT_FALSE(mixed_page.turns[0].stderr_truncated);

  // R4-H6 + R4-M2: Shared-prefix decision options middle-elide distinguishing suffixes with
  // optionsTruncated=true, decisionsTruncated/totalBatchedUserDecisions reflect omitted decisions,
  // loadDecisions paginates full untruncated decisions within 60 KiB, selectedOptions parses exact
  // indices, AND oversized workspace_path/tray_key STILL obey the 60 KiB detail bound!
  std::optional<BrowserDiscussionActionPayload> const nudge_with_opts = parse_browser_discussion_action(
      R"({"action":"nudge","discussionId":"disc-9","requestId":"r-opt","message":"Extra note","selectedOptions":[{"decisionId":"u1","optionIndex":1,"optionToken":"0123456789abcdef"}]})");
  if (!nudge_with_opts.has_value()) {
    FAIL() << "expected parsed nudge action with selectedOptions";
    return;
  }
  ASSERT_EQ(nudge_with_opts->selected_options.size(), 1U);
  EXPECT_EQ(nudge_with_opts->selected_options[0].decision_id, "u1");
  EXPECT_EQ(nudge_with_opts->selected_options[0].option_index, 1U);
  EXPECT_EQ(nudge_with_opts->selected_options[0].option_token, "0123456789abcdef");

  std::string const shared_prefix(160U, 'P');
  std::string const full_opt_a = shared_prefix + " -- OPTION_ALPHA";
  std::string const full_opt_b = shared_prefix + " -- OPTION_BETA";
  disc.batched_user_decisions.clear();
  for (int i = 0; i < 60; ++i) {
    disc.batched_user_decisions.push_back(DiscussionUserDecision{
        .id = "u" + std::to_string(i + 1),
        .question = "Decision question " + std::to_string(i + 1) + " " + std::string(1500U, 'Q'),
        .options = {full_opt_a, full_opt_b},
        .recommendation = full_opt_a,
        .raised_at_nudge_sequence = 0U,
    });
  }
  std::optional<std::string> const compact_dec_detail =
      serialize_discussion_detail_event(disc, 1U, false, static_cast<std::size_t>(16U) * 1024U);
  if (!compact_dec_detail.has_value()) {
    FAIL() << "expected compacted discussion detail JSON";
    return;
  }
  EXPECT_LE(compact_dec_detail->size(), static_cast<std::size_t>(16U) * 1024U);
  discussion_wire::DiscussionDetailEvent wire_detail;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*compact_dec_detail, &wire_detail).ok());
  EXPECT_EQ(wire_detail.discussion().total_batched_user_decisions(), 60U);
  EXPECT_TRUE(wire_detail.discussion().decisions_truncated());
  ASSERT_GT(wire_detail.discussion().batched_user_decisions_size(), 0);
  auto const& first_dec = wire_detail.discussion().batched_user_decisions(0);
  EXPECT_TRUE(first_dec.options_truncated());
  ASSERT_EQ(first_dec.options_size(), 2);
  ASSERT_EQ(first_dec.option_tokens_size(), 2);
  EXPECT_EQ(first_dec.option_tokens(0), discussion_option_token(full_opt_a));
  EXPECT_EQ(first_dec.option_tokens(1), discussion_option_token(full_opt_b));
  EXPECT_NE(first_dec.option_tokens(0), first_dec.option_tokens(1));
  EXPECT_NE(first_dec.options(0).find("OPTION_ALPHA"), std::string::npos);
  EXPECT_NE(first_dec.options(1).find("OPTION_BETA"), std::string::npos);
  EXPECT_NE(first_dec.options(0), first_dec.options(1));

  // Paginated loadDecisions delivers FULL untruncated options + matching tokens inside <= 60 KiB!
  std::optional<std::string> const dec_page_json = serialize_discussion_decisions_page_event(
      disc, DiscussionDecisionsPageRequest{
                .from_index = 0U,
                .from_field = {},
                .max_decisions = 10U,
                .request_id = "req-dec-1",
                .expected_summary_revision = disc.summary_revision,
            });
  if (!dec_page_json.has_value()) {
    FAIL() << "expected decisions page JSON";
    return;
  }
  EXPECT_LE(dec_page_json->size(), static_cast<std::size_t>(60U) * 1024U);
  discussion_wire::DiscussionDecisionsPageEvent dec_page;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*dec_page_json, &dec_page).ok());
  EXPECT_EQ(dec_page.event(), "discussionDecisionsPage");
  EXPECT_EQ(dec_page.request_id(), "req-dec-1");
  EXPECT_EQ(dec_page.total_decisions(), 60U);
  EXPECT_TRUE(dec_page.has_more());
  ASSERT_GT(dec_page.decisions_size(), 0);
  EXPECT_FALSE(dec_page.decisions(0).options_truncated());
  ASSERT_EQ(dec_page.decisions(0).options_size(), 2);
  ASSERT_EQ(dec_page.decisions(0).option_tokens_size(), 2);
  EXPECT_EQ(dec_page.decisions(0).options(0), full_opt_a);
  EXPECT_EQ(dec_page.decisions(0).options(1), full_opt_b);
  EXPECT_EQ(dec_page.decisions(0).option_tokens(0), first_dec.option_tokens(0));
  EXPECT_EQ(dec_page.decisions(0).option_tokens(1), first_dec.option_tokens(1));

  // R6-H4: Both a legacy 2,000-option decision (<= 16 KiB) AND 16 x 2,048-byte `<`-escaped valid
  // options (<= 60 KiB) MUST paginate options LOSSLESSLY across pages with every choice & token!
  Discussion many_opts_disc = disc;
  many_opts_disc.batched_user_decisions.clear();
  DiscussionUserDecision huge_opt_dec{
      .id = "u-huge",
      .question = "Pick from 2000 legacy options",
      .options = {},
      .recommendation = "opt-0",
      .raised_at_nudge_sequence = 0U,
  };
  huge_opt_dec.options.reserve(2000U);
  for (int i = 0; i < 2000; ++i) {
    huge_opt_dec.options.push_back("option-payload-value-index-" + std::to_string(i));
  }
  std::vector<std::string> const expected_2k_opts = huge_opt_dec.options;
  many_opts_disc.batched_user_decisions.push_back(std::move(huge_opt_dec));

  std::vector<std::string> reassembled_2k_opts;
  std::vector<std::string> reassembled_2k_tokens;
  std::size_t opt_page_idx = 0U;
  std::size_t opt_cursor = 0U;
  std::size_t opt_pages = 0U;
  while (opt_pages < 64U) {
    std::optional<std::string> const page_json = serialize_discussion_decisions_page_event(
        many_opts_disc, DiscussionDecisionsPageRequest{
                            .from_index = opt_page_idx,
                            .from_option_index = opt_cursor,
                            .from_field = {},
                            .max_decisions = 10U,
                            .request_id = "req-2k",
                            .max_bytes = static_cast<std::size_t>(16U) * 1024U,
                            .expected_summary_revision = many_opts_disc.summary_revision,
                        });
    if (!page_json.has_value()) {
      FAIL() << "expected bounded 2000-option decisions page JSON";
      return;
    }
    EXPECT_LE(page_json->size(), static_cast<std::size_t>(16U) * 1024U);
    discussion_wire::DiscussionDecisionsPageEvent page_msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*page_json, &page_msg).ok());
    ASSERT_EQ(page_msg.decisions_size(), 1);
    auto const& d = page_msg.decisions(0);
    EXPECT_EQ(d.option_start_index(), opt_cursor);
    EXPECT_EQ(d.total_options(), 2000U);
    ASSERT_EQ(d.options_size(), d.option_tokens_size());
    EXPECT_GT(d.options_size(), 0);
    for (int k = 0; k < d.options_size(); ++k) {
      reassembled_2k_opts.push_back(d.options(k));
      reassembled_2k_tokens.push_back(d.option_tokens(k));
    }
    ++opt_pages;
    if (!page_msg.has_more()) {
      break;
    }
    opt_page_idx = page_msg.next_index();
    opt_cursor = page_msg.next_option_index();
  }
  EXPECT_GT(opt_pages, 1U);
  ASSERT_EQ(reassembled_2k_opts.size(), 2000U);
  EXPECT_EQ(reassembled_2k_opts, expected_2k_opts);
  for (std::size_t i = 0U; i < expected_2k_opts.size(); ++i) {
    EXPECT_EQ(reassembled_2k_tokens[i], discussion_option_token(expected_2k_opts[i]));
  }

  // Also test 16 x 2,048-byte `<`-escaped valid options (6x protobuf-JSON expansion -> ~196 KiB
  // raw JSON) paginated losslessly inside <= 60 KiB frames!
  Discussion escaped_opts_disc = disc;
  escaped_opts_disc.batched_user_decisions.clear();
  DiscussionUserDecision escaped_dec{
      .id = "u-esc",
      .question = "Pick from 16 escaped 2 KiB options",
      .options = {},
      .recommendation = "first",
      .raised_at_nudge_sequence = 0U,
  };
  for (int i = 0; i < 16; ++i) {
    escaped_dec.options.push_back("opt" + std::to_string(i) + ":" + std::string(2000U, '<'));
  }
  std::vector<std::string> const expected_esc_opts = escaped_dec.options;
  escaped_opts_disc.batched_user_decisions.push_back(std::move(escaped_dec));

  std::vector<std::string> reassembled_esc_opts;
  std::vector<std::string> reassembled_esc_tokens;
  opt_page_idx = 0U;
  opt_cursor = 0U;
  opt_pages = 0U;
  while (opt_pages < 32U) {
    std::optional<std::string> const page_json = serialize_discussion_decisions_page_event(
        escaped_opts_disc, DiscussionDecisionsPageRequest{
                               .from_index = opt_page_idx,
                               .from_option_index = opt_cursor,
                               .from_field = {},
                               .max_decisions = 10U,
                               .request_id = "req-esc",
                               .max_bytes = static_cast<std::size_t>(60U) * 1024U,
                               .expected_summary_revision = escaped_opts_disc.summary_revision,
                           });
    if (!page_json.has_value()) {
      FAIL() << "expected bounded escaped-options page JSON";
      return;
    }
    EXPECT_LE(page_json->size(), static_cast<std::size_t>(60U) * 1024U);
    discussion_wire::DiscussionDecisionsPageEvent page_msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*page_json, &page_msg).ok());
    ASSERT_EQ(page_msg.decisions_size(), 1);
    auto const& d = page_msg.decisions(0);
    ASSERT_EQ(d.options_size(), d.option_tokens_size());
    EXPECT_GT(d.options_size(), 0);
    for (int k = 0; k < d.options_size(); ++k) {
      reassembled_esc_opts.push_back(d.options(k));
      reassembled_esc_tokens.push_back(d.option_tokens(k));
    }
    ++opt_pages;
    if (!page_msg.has_more()) {
      break;
    }
    opt_page_idx = page_msg.next_index();
    opt_cursor = page_msg.next_option_index();
  }
  EXPECT_GT(opt_pages, 1U);
  ASSERT_EQ(reassembled_esc_opts.size(), 16U);
  EXPECT_EQ(reassembled_esc_opts, expected_esc_opts);
  for (std::size_t i = 0U; i < expected_esc_opts.size(); ++i) {
    EXPECT_EQ(reassembled_esc_tokens[i], discussion_option_token(expected_esc_opts[i]));
  }

  // R4-M2: Even gigantic workspace_path and tray_key MUST stay <= 60 KiB unconditionally!
  Discussion huge_paths_disc = disc;
  huge_paths_disc.location.workspace_path = "/" + std::string(100000U, 'W');
  huge_paths_disc.location.tray_key = "external:/" + std::string(100000U, 'K');
  huge_paths_disc.location.tray_label = std::string(50000U, 'L');
  std::optional<std::string> const bounded_huge_paths =
      serialize_discussion_detail_event(huge_paths_disc, 1U, false);
  if (!bounded_huge_paths.has_value()) {
    FAIL() << "expected bounded huge paths detail JSON";
    return;
  }
  EXPECT_LE(bounded_huge_paths->size(), static_cast<std::size_t>(60U) * 1024U);

  // Correlated handoff & nudge result events (ok & error cases).
  std::optional<std::string> const ok_handoff =
      serialize_discussion_handoff_result_event(DiscussionHandoffResultEventInput{
          .request_id = "ho-1",
          .discussion_id = "disc-9",
          .ok = true,
          .session_id = "agent-77",
      });
  if (!ok_handoff.has_value()) {
    FAIL() << "expected handoff ok event JSON";
    return;
  }
  EXPECT_NE(ok_handoff->find("\"event\":\"discussionHandoffResult\""), std::string::npos);
  EXPECT_NE(ok_handoff->find("\"requestId\":\"ho-1\""), std::string::npos);
  EXPECT_NE(ok_handoff->find("\"ok\":true"), std::string::npos);
  EXPECT_NE(ok_handoff->find("\"sessionId\":\"agent-77\""), std::string::npos);

  std::optional<std::string> const err_handoff =
      serialize_discussion_handoff_result_event(DiscussionHandoffResultEventInput{
          .request_id = "ho-2",
          .discussion_id = "disc-9",
          .ok = false,
          .error = "Stale revision",
      });
  if (!err_handoff.has_value()) {
    FAIL() << "expected handoff error event JSON";
    return;
  }
  EXPECT_NE(err_handoff->find("\"ok\":false"), std::string::npos);
  EXPECT_NE(err_handoff->find("\"error\":\"Stale revision\""), std::string::npos);

  std::optional<std::string> const err_nudge =
      serialize_discussion_nudge_result_event(DiscussionNudgeResultEventInput{
          .request_id = "nu-1",
          .discussion_id = "disc-9",
          .ok = false,
          .error = "Failed to save discussions",
      });
  if (!err_nudge.has_value()) {
    FAIL() << "expected nudge error event JSON";
    return;
  }
  EXPECT_NE(err_nudge->find("\"event\":\"discussionNudgeResult\""), std::string::npos);
  EXPECT_NE(err_nudge->find("\"requestId\":\"nu-1\""), std::string::npos);
  EXPECT_NE(err_nudge->find("\"ok\":false"), std::string::npos);
  EXPECT_NE(err_nudge->find("\"error\":\"Failed to save discussions\""), std::string::npos);

  // R7-H3 Gap A: 32 x 2,048-byte questions with short Yes/No options MUST set textTruncated=true
  // and decisionsTruncated=true in discussionDetail AND reassemble 100% losslessly via
  // loadDecisions!
  Discussion long_q_disc = disc;
  long_q_disc.batched_user_decisions.clear();
  std::vector<std::string> expected_questions;
  for (int i = 0; i < 32; ++i) {
    std::string q =
        "Q" + std::to_string(i) + "-" + std::string(1900U, 'q') + "-END-" + std::to_string(i);
    expected_questions.push_back(q);
    long_q_disc.batched_user_decisions.push_back(DiscussionUserDecision{
        .id = "uq-" + std::to_string(i),
        .question = std::move(q),
        .options = {"Yes", "No"},
        .recommendation = "Yes",
        .raised_at_nudge_sequence = 0U,
    });
  }
  std::optional<std::string> const long_q_detail_json =
      serialize_discussion_detail_event(long_q_disc, std::nullopt, false);
  ASSERT_TRUE(long_q_detail_json.has_value());
  EXPECT_LE(long_q_detail_json->size(), static_cast<std::size_t>(60U) * 1024U);
  discussion_wire::DiscussionDetailEvent long_q_detail_msg;
  ASSERT_TRUE(
      google::protobuf::json::JsonStringToMessage(*long_q_detail_json, &long_q_detail_msg).ok());
  EXPECT_TRUE(long_q_detail_msg.discussion().decisions_truncated());
  ASSERT_GT(long_q_detail_msg.discussion().batched_user_decisions_size(), 0);
  EXPECT_TRUE(long_q_detail_msg.discussion().batched_user_decisions(0).text_truncated());

  // R7-H3 Gap B: Single 32 KiB legacy option + 20 KiB legacy question + 12 KiB legacy rec MUST
  // stream 100% losslessly via byte-offset chunks strictly within <= 16 KiB!
  Discussion oversized_single_disc = disc;
  oversized_single_disc.batched_user_decisions.clear();
  std::string const giant_q = "BEGIN_Q:" + std::string(20000U, 'Q') + ":END_Q";
  std::string const giant_rec = "BEGIN_R:" + std::string(12000U, 'R') + ":END_R";
  std::string const giant_opt = "BEGIN_OPT:" + std::string(32000U, 'O') + ":END_OPT";
  std::string const small_opt = "Small option 2";
  oversized_single_disc.batched_user_decisions.push_back(DiscussionUserDecision{
      .id = "u-giant",
      .question = giant_q,
      .options = {giant_opt, small_opt},
      .recommendation = giant_rec,
      .raised_at_nudge_sequence = 0U,
  });

  std::string reassembled_q;
  std::string reassembled_rec;
  std::vector<std::string> reassembled_giant_opts(2U);
  std::vector<std::string> reassembled_giant_tokens(2U);
  std::size_t cur_idx = 0U;
  std::size_t cur_opt = 0U;
  std::string cur_field;
  std::size_t cur_off = 0U;
  std::size_t chunk_pages = 0U;
  constexpr std::size_t TIGHT_DEC_PAGE = static_cast<std::size_t>(16U) * 1024U;
  while (chunk_pages < 40U) {
    std::optional<std::string> const page_json = serialize_discussion_decisions_page_event(
        oversized_single_disc,
        DiscussionDecisionsPageRequest{
            .from_index = cur_idx,
            .from_option_index = cur_opt,
            .from_field = cur_field,
            .from_byte_offset = cur_off,
            .max_decisions = 5U,
            .request_id = "req-giant",
            .max_bytes = TIGHT_DEC_PAGE,
            .expected_summary_revision = oversized_single_disc.summary_revision,
        });
    ASSERT_TRUE(page_json.has_value());
    EXPECT_LE(page_json->size(), TIGHT_DEC_PAGE);
    discussion_wire::DiscussionDecisionsPageEvent page_msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*page_json, &page_msg).ok());
    ASSERT_EQ(page_msg.decisions_size(), 1);
    auto const& d = page_msg.decisions(0);
    if (!d.question().empty()) {
      if (d.question_byte_offset() > 0U) {
        reassembled_q += d.question();
      } else {
        reassembled_q = d.question();
      }
    }
    if (!d.recommendation().empty()) {
      if (d.recommendation_byte_offset() > 0U) {
        reassembled_rec += d.recommendation();
      } else {
        reassembled_rec = d.recommendation();
      }
    }
    for (int k = 0; k < d.options_size(); ++k) {
      std::size_t const slot = static_cast<std::size_t>(d.option_start_index()) + k;
      ASSERT_LT(slot, reassembled_giant_opts.size());
      if (d.option_byte_offset() > 0U && k == 0) {
        reassembled_giant_opts[slot] += d.options(k);
      } else {
        reassembled_giant_opts[slot] = d.options(k);
      }
      reassembled_giant_tokens[slot] = d.option_tokens(k);
    }
    ++chunk_pages;
    if (!page_msg.has_more()) {
      break;
    }
    cur_idx = page_msg.next_index();
    cur_opt = page_msg.next_option_index();
    cur_field = page_msg.next_field();
    cur_off = page_msg.next_byte_offset();
  }
  EXPECT_GT(chunk_pages, 3U);
  EXPECT_EQ(reassembled_q, giant_q);
  EXPECT_EQ(reassembled_rec, giant_rec);
  EXPECT_EQ(reassembled_giant_opts[0], giant_opt);
  EXPECT_EQ(reassembled_giant_opts[1], small_opt);
  EXPECT_EQ(reassembled_giant_tokens[0], discussion_option_token(giant_opt));
  EXPECT_EQ(reassembled_giant_tokens[1], discussion_option_token(small_opt));

  // R7-M3: Final-turn alternative emits alternativePendingProviders containing the proposer!
  Discussion alt_disc = disc;
  alt_disc.batched_user_decisions.clear();
  alt_disc.curated_trail.clear();
  alt_disc.nudges.clear();
  alt_disc.current_points = {
      DiscussionDecisionPoint{
          .id = DecisionPointId("p1"),
          .revision = 1U,
          .title = "Transport",
          .recommendation = "Option A",
      },
  };
  alt_disc.current_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .brief_revision = alt_disc.brief_revision,
          .provider = AgentProvider::ANTIGRAVITY,
          .stance = DiscussionPointStanceKind::SUPPORT,
          .rationale = "Simpler",
          .alternative = std::nullopt,
          .turn_number = 5U,
      },
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .brief_revision = alt_disc.brief_revision,
          .provider = AgentProvider::CODEX,
          .stance = DiscussionPointStanceKind::DISSENT,
          .rationale = "Prefer B",
          .alternative = std::string("Option B"),
          .turn_number = 6U,
      },
  };
  std::optional<std::string> const alt_detail_json =
      serialize_discussion_detail_event(alt_disc, std::nullopt, false);
  ASSERT_TRUE(alt_detail_json.has_value());
  discussion_wire::DiscussionDetailEvent alt_detail_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*alt_detail_json, &alt_detail_msg).ok());
  ASSERT_EQ(alt_detail_msg.discussion().points_size(), 1);
  ASSERT_EQ(alt_detail_msg.discussion().points(0).stances_size(), 2);
  auto const& rev_stance = alt_detail_msg.discussion().points(0).stances(1);
  EXPECT_EQ(rev_stance.alternative(), "Option B");
  ASSERT_EQ(rev_stance.alternative_pending_providers_size(), 1);
  EXPECT_EQ(rev_stance.alternative_pending_providers(0).wire(), "antigravity");

  // R8-H3: When Pass 4 middle-elides long decision options in the detail summary event, the wire
  // payload MUST explicitly set options_elided=true so clients disable blind option selection until
  // full lossless decisions are loaded.
  Discussion elided_disc = disc;
  elided_disc.batched_user_decisions.clear();
  for (int i = 0; i < 32; ++i) {
    elided_disc.batched_user_decisions.push_back(DiscussionUserDecision{
        .id = "elide-" + std::to_string(i),
        .question = "Decision question " + std::to_string(i),
        .options =
            {
                std::string(90U, 'P') + "MIDDLE_ALPHA_" + std::to_string(i) + std::string(90U, 'S'),
                std::string(90U, 'P') + "MIDDLE_BETA_" + std::to_string(i) + std::string(90U, 'S'),
            },
        .recommendation = "Option A",
    });
  }
  std::optional<std::string> const elided_json =
      serialize_discussion_detail_event(elided_disc, std::nullopt, false, std::size_t{12U} * 1024U);
  ASSERT_TRUE(elided_json.has_value());
  discussion_wire::DiscussionDetailEvent elided_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*elided_json, &elided_msg).ok());
  EXPECT_TRUE(elided_msg.discussion().decisions_truncated());
  ASSERT_GT(elided_msg.discussion().batched_user_decisions_size(), 0);
  EXPECT_TRUE(elided_msg.discussion().batched_user_decisions(0).options_elided());
  EXPECT_TRUE(elided_msg.discussion().batched_user_decisions(0).options_truncated());

  // R9-H2: Decision pagination binds requests/responses to summary_revision and rejects stale or
  // out-of-range continuation cursors with stale_revision=true instead of clamping them!
  Discussion rev_disc = disc;
  rev_disc.summary_revision = 7U;
  rev_disc.batched_user_decisions = {
      DiscussionUserDecision{
          .id = "u",
          .question = "Which path?",
          .options = {"DROP"},
          .recommendation = "DROP",
      },
  };
  {
    std::optional<std::string> const mismatch_json =
        serialize_discussion_decisions_page_event(rev_disc, DiscussionDecisionsPageRequest{
                                                                .from_index = 0U,
                                                                .from_option_index = 0U,
                                                                .from_field = "option",
                                                                .from_byte_offset = 0U,
                                                                .max_decisions = 5U,
                                                                .request_id = "req-rev-mismatch",
                                                                .expected_summary_revision = 6U,
                                                            });
    ASSERT_TRUE(mismatch_json.has_value());
    discussion_wire::DiscussionDecisionsPageEvent msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*mismatch_json, &msg).ok());
    EXPECT_TRUE(msg.stale_revision());
    EXPECT_EQ(msg.summary_revision(), 7U);
    EXPECT_EQ(msg.decisions_size(), 0);
    EXPECT_FALSE(msg.has_more());
  }
  {
    // Out-of-range continuation byte offset (e.g. 60905 into 4-byte "DROP") MUST emit
    // stale_revision=true rather than clamping to 4!
    std::optional<std::string> const oob_json =
        serialize_discussion_decisions_page_event(rev_disc, DiscussionDecisionsPageRequest{
                                                                .from_index = 0U,
                                                                .from_option_index = 0U,
                                                                .from_field = "option",
                                                                .from_byte_offset = 60905U,
                                                                .max_decisions = 5U,
                                                                .request_id = "req-oob-offset",
                                                                .expected_summary_revision = 7U,
                                                            });
    ASSERT_TRUE(oob_json.has_value());
    discussion_wire::DiscussionDecisionsPageEvent msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*oob_json, &msg).ok());
    EXPECT_TRUE(msg.stale_revision());
    EXPECT_EQ(msg.decisions_size(), 0);
    EXPECT_FALSE(msg.has_more());
  }

  // R9-M2: Compacted approved handoff prompt sets approved_handoff_prompt_truncated=true and
  // streams 100% losslessly via serialize_discussion_handoff_prompt_page_event within 60 KiB!
  Discussion big_handoff_disc = disc;
  big_handoff_disc.summary_revision = 9U;
  big_handoff_disc.handoff_summary_revision = 9U;
  std::string const full_approved =
      "START_APPROVED:" + std::string(std::size_t{100U} * 1024U, 'A') + ":END_APPROVED";
  big_handoff_disc.approved_handoff_prompt = full_approved;
  std::optional<std::string> const compacted_detail_json = serialize_discussion_detail_event(
      big_handoff_disc, std::nullopt, false, static_cast<std::size_t>(60U) * 1024U);
  ASSERT_TRUE(compacted_detail_json.has_value());
  discussion_wire::DiscussionDetailEvent compacted_detail_msg;
  ASSERT_TRUE(
      google::protobuf::json::JsonStringToMessage(*compacted_detail_json, &compacted_detail_msg)
          .ok());
  EXPECT_TRUE(compacted_detail_msg.discussion().approved_handoff_prompt_truncated());

  std::string reassembled_approved;
  std::size_t prompt_offset = 0U;
  std::size_t prompt_pages = 0U;
  while (prompt_pages < 20U) {
    std::optional<std::string> const page_json = serialize_discussion_handoff_prompt_page_event(
        big_handoff_disc, DiscussionHandoffPromptPageRequest{
                              .field = "approved",
                              .from_byte_offset = prompt_offset,
                              .request_id = "req-hp",
                              .max_bytes = static_cast<std::size_t>(48U) * 1024U,
                              .expected_summary_revision = 9U,
                          });
    ASSERT_TRUE(page_json.has_value());
    EXPECT_LE(page_json->size(), static_cast<std::size_t>(48U) * 1024U);
    discussion_wire::DiscussionHandoffPromptPageEvent page_msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*page_json, &page_msg).ok());
    EXPECT_FALSE(page_msg.stale_revision());
    EXPECT_EQ(page_msg.summary_revision(), 9U);
    EXPECT_EQ(page_msg.byte_offset(), prompt_offset);
    EXPECT_EQ(page_msg.total_bytes(), full_approved.size());
    reassembled_approved += page_msg.chunk();
    ++prompt_pages;
    if (!page_msg.has_more()) {
      break;
    }
    prompt_offset = page_msg.next_byte_offset();
  }
  EXPECT_GT(prompt_pages, 1U);
  EXPECT_EQ(reassembled_approved, full_approved);

  // Stale revision on loadHandoffPrompt MUST return stale_revision=true!
  std::optional<std::string> const stale_hp_json = serialize_discussion_handoff_prompt_page_event(
      big_handoff_disc, DiscussionHandoffPromptPageRequest{
                            .field = "approved",
                            .from_byte_offset = 0U,
                            .request_id = "req-hp-stale",
                            .expected_summary_revision = 8U,
                        });
  ASSERT_TRUE(stale_hp_json.has_value());
  discussion_wire::DiscussionHandoffPromptPageEvent stale_hp_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*stale_hp_json, &stale_hp_msg).ok());
  EXPECT_TRUE(stale_hp_msg.stale_revision());
  EXPECT_TRUE(stale_hp_msg.chunk().empty());

  // R10-M5: Unbound expected_summary_revision == 0 MUST also be rejected as stale when
  // summary_revision > 0 for both loadDecisions and loadHandoffPrompt!
  {
    std::optional<std::string> const zero_dec_json =
        serialize_discussion_decisions_page_event(rev_disc, DiscussionDecisionsPageRequest{
                                                                .from_index = 0U,
                                                                .from_option_index = 0U,
                                                                .from_field = {},
                                                                .from_byte_offset = 0U,
                                                                .max_decisions = 5U,
                                                                .request_id = "req-zero-dec",
                                                                .expected_summary_revision = 0U,
                                                            });
    ASSERT_TRUE(zero_dec_json.has_value());
    discussion_wire::DiscussionDecisionsPageEvent zero_dec_msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*zero_dec_json, &zero_dec_msg).ok());
    EXPECT_TRUE(zero_dec_msg.stale_revision());
    EXPECT_EQ(zero_dec_msg.decisions_size(), 0);

    std::optional<std::string> const zero_hp_json = serialize_discussion_handoff_prompt_page_event(
        big_handoff_disc, DiscussionHandoffPromptPageRequest{
                              .field = "approved",
                              .from_byte_offset = 0U,
                              .request_id = "req-zero-hp",
                              .expected_summary_revision = 0U,
                          });
    ASSERT_TRUE(zero_hp_json.has_value());
    discussion_wire::DiscussionHandoffPromptPageEvent zero_hp_msg;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*zero_hp_json, &zero_hp_msg).ok());
    EXPECT_TRUE(zero_hp_msg.stale_revision());
    EXPECT_TRUE(zero_hp_msg.chunk().empty());
  }

  // R10-M3: Accepted handoff prompts containing JSON-escapable ASCII control characters such as
  // form-feed (\x0c) and ESC (\x1b) MUST be recovered 100% byte-for-byte via BOTH detail and
  // loadHandoffPrompt without '?' replacement!
  {
    Discussion ctrl_disc = disc;
    ctrl_disc.summary_revision = 11U;
    ctrl_disc.handoff_summary_revision = 11U;
    std::string const exact_ctrl_prompt =
        "CTRL_HEAD\x0c"
        "MIDDLE\x1b" +
        std::string(std::size_t{90U} * 1024U, 'B') +
        "\x0c"
        "CTRL_TAIL_\xF0\x9F\x9A\x80";
    ctrl_disc.approved_handoff_prompt = exact_ctrl_prompt;
    std::optional<std::string> const ctrl_detail_json = serialize_discussion_detail_event(
        ctrl_disc, std::nullopt, false, static_cast<std::size_t>(60U) * 1024U);
    ASSERT_TRUE(ctrl_detail_json.has_value());
    discussion_wire::DiscussionDetailEvent ctrl_detail_msg;
    ASSERT_TRUE(
        google::protobuf::json::JsonStringToMessage(*ctrl_detail_json, &ctrl_detail_msg).ok());
    EXPECT_TRUE(ctrl_detail_msg.discussion().approved_handoff_prompt_truncated());

    std::string reassembled_ctrl;
    std::size_t ctrl_off = 0U;
    std::size_t ctrl_pages = 0U;
    while (ctrl_pages < 20U) {
      std::optional<std::string> const page_json = serialize_discussion_handoff_prompt_page_event(
          ctrl_disc, DiscussionHandoffPromptPageRequest{
                         .field = "approved",
                         .from_byte_offset = ctrl_off,
                         .request_id = "req-hp-ctrl",
                         .max_bytes = static_cast<std::size_t>(48U) * 1024U,
                         .expected_summary_revision = 11U,
                     });
      ASSERT_TRUE(page_json.has_value());
      EXPECT_LE(page_json->size(), static_cast<std::size_t>(48U) * 1024U);
      discussion_wire::DiscussionHandoffPromptPageEvent page_msg;
      ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*page_json, &page_msg).ok());
      EXPECT_FALSE(page_msg.stale_revision());
      EXPECT_EQ(page_msg.byte_offset(), ctrl_off);
      EXPECT_EQ(page_msg.total_bytes(), exact_ctrl_prompt.size());
      reassembled_ctrl += page_msg.chunk();
      ++ctrl_pages;
      if (!page_msg.has_more()) {
        break;
      }
      ctrl_off = page_msg.next_byte_offset();
    }
    EXPECT_GT(ctrl_pages, 1U);
    EXPECT_EQ(reassembled_ctrl, exact_ctrl_prompt);

    // Short form-feed prompt fits directly in discussionDetail without replacement or truncation!
    ctrl_disc.status_detail.reset();
    ctrl_disc.current_brief = "Short brief";
    ctrl_disc.current_points.clear();
    ctrl_disc.batched_user_decisions.clear();
    ctrl_disc.nudges.clear();
    ctrl_disc.approved_handoff_prompt = std::string("PAGE1\x0cPAGE2");
    std::optional<std::string> const short_ctrl_json = serialize_discussion_detail_event(
        ctrl_disc, std::nullopt, false, static_cast<std::size_t>(60U) * 1024U);
    ASSERT_TRUE(short_ctrl_json.has_value());
    discussion_wire::DiscussionDetailEvent short_ctrl_msg;
    ASSERT_TRUE(
        google::protobuf::json::JsonStringToMessage(*short_ctrl_json, &short_ctrl_msg).ok());
    EXPECT_FALSE(short_ctrl_msg.discussion().approved_handoff_prompt_truncated());
    EXPECT_EQ(short_ctrl_msg.discussion().approved_handoff_prompt(), std::string("PAGE1\x0cPAGE2"));
  }
}

TEST(WorkspaceParentWireTest, SerializesCodingReviewCheckpointAndParsesReviewActions) {
  std::optional<BrowserDiscussionActionPayload> const review_action =
      parse_browser_discussion_action(
          R"({"action":"reviewDiff","discussionId":"disc-7","testOutput":"pytest: 3 passed"})");
  if (!review_action.has_value()) {
    FAIL() << "expected reviewDiff action to parse";
    return;
  }
  EXPECT_EQ(review_action->action, "reviewDiff");
  EXPECT_EQ(review_action->discussion_id, "disc-7");
  EXPECT_EQ(review_action->test_output, "pytest: 3 passed");

  std::optional<BrowserDiscussionActionPayload> const send_action = parse_browser_discussion_action(
      R"({"action":"sendReviewFindings","discussionId":"disc-7","checkpointId":"chk-1","passNumber":2})");
  if (!send_action.has_value()) {
    FAIL() << "expected sendReviewFindings action to parse";
    return;
  }
  EXPECT_EQ(send_action->action, "sendReviewFindings");
  EXPECT_EQ(send_action->discussion_id, "disc-7");
  EXPECT_EQ(send_action->checkpoint_id, "chk-1");
  EXPECT_EQ(send_action->pass_number, 2U);

  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-7"),
          .topic = "Coding review wire serialization",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));
  disc.state = AgentSessionState::UNREAD_FINISHED;
  disc.burst_in_progress = false;
  disc.bound_implementer_session_id = AgentSessionId("agent-5");
  disc.bound_implementer_provider = AgentProvider::CODEX;

  CodingReviewCheckpoint checkpoint{
      .id = CheckpointId("chk-1"),
      .pass_number = 1U,
      .burst_turns_completed = 1U,
      .implementer_session_id = AgentSessionId("agent-5"),
      .implementer_provider = AgentProvider::CODEX,
      .reviewer_provider = AgentProvider::ANTIGRAVITY,
      .status = ReviewCheckpointStatus::FINDINGS_READY,
      .snapshot_fingerprint = SnapshotFingerprint("0123456789abcdef"),
      .base_commit = "aaaa1111",
      .head_commit = "bbbb2222",
      .snapshot_incomplete = true,
      .incomplete_reasons = {"skipped sensitive untracked file .env"},
      .reviewer_summary = "Found null deref in handler.",
      .reviewer_refs = {},
      .findings =
          {
              ReviewFinding{
                  .finding_id = "f1",
                  .resolution_revision = 1U,
                  .title = "Guard null response",
                  .proposed_resolution = "Check pointer before dereference",
                  .refs = {"src/handler.cc:42"},
              },
              ReviewFinding{
                  .finding_id = "f2",
                  .resolution_revision = 1U,
                  .title = "Keep helper private",
                  .proposed_resolution = "Put helper in anonymous namespace",
                  .refs = {"src/handler.cc:10"},
              },
          },
      .finding_stances =
          {
              ReviewFindingStance{
                  .finding_id = "f1",
                  .resolution_revision = 1U,
                  .provider = AgentProvider::ANTIGRAVITY,
                  .stance = DiscussionPointStanceKind::SUPPORT,
                  .rationale = "Prevents crash",
                  .pass_number = 1U,
              },
              ReviewFindingStance{
                  .finding_id = "f2",
                  .resolution_revision = 1U,
                  .provider = AgentProvider::ANTIGRAVITY,
                  .stance = DiscussionPointStanceKind::SUPPORT,
                  .rationale = "Minimizes API surface",
                  .pass_number = 1U,
              },
              ReviewFindingStance{
                  .finding_id = "f1",
                  .resolution_revision = 1U,
                  .provider = AgentProvider::CODEX,
                  .stance = DiscussionPointStanceKind::DISSENT,
                  .rationale = "Caller guarantees non-null",
                  .pass_number = 1U,
              },
              ReviewFindingStance{
                  .finding_id = "f2",
                  .resolution_revision = 1U,
                  .provider = AgentProvider::CODEX,
                  .stance = DiscussionPointStanceKind::SUPPORT,
                  .rationale = "Agreed",
                  .pass_number = 1U,
              },
          },
      .implementer_replies = {},
  };
  disc.review_checkpoints.push_back(std::move(checkpoint));

  std::optional<std::string> const detail_json =
      serialize_discussion_detail_event(disc, std::nullopt, /*has_live_implementer=*/true);
  if (!detail_json.has_value()) {
    FAIL() << "expected discussion detail JSON";
    return;
  }

  discussion_wire::DiscussionDetailEvent detail_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*detail_json, &detail_msg).ok());
  EXPECT_TRUE(detail_msg.discussion().can_review_diff());
  ASSERT_TRUE(detail_msg.discussion().has_active_review_checkpoint());
  auto const& wire_chk = detail_msg.discussion().active_review_checkpoint();
  EXPECT_EQ(wire_chk.id(), "chk-1");
  EXPECT_EQ(wire_chk.pass_number(), 1U);
  EXPECT_EQ(wire_chk.status(), "findingsReady");
  EXPECT_EQ(wire_chk.status_label(), "Findings ready");
  EXPECT_TRUE(wire_chk.snapshot_incomplete());
  EXPECT_TRUE(wire_chk.can_send_to_implementer());
  ASSERT_EQ(wire_chk.findings_size(), 2);
  // Controversial findings must sort before Agreed findings.
  EXPECT_EQ(wire_chk.findings(0).finding_id(), "f1");
  EXPECT_EQ(wire_chk.findings(0).consensus(), "controversial");
  EXPECT_EQ(wire_chk.findings(1).finding_id(), "f2");
  EXPECT_EQ(wire_chk.findings(1).consensus(), "agreed");
}

TEST(WorkspaceParentWireTest, SerializesLiveProgressInDetailAndProgressEvents) {
  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-live"),
          .topic = "Live streaming progress",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1700000000000));
  disc.state = AgentSessionState::WORKING;
  disc.active_turns = {
      DiscussionActiveTurn{
          .attempt_id = 1U,
          .provider = AgentProvider::ANTIGRAVITY,
          .role = DiscussionTurnRole::PROPOSER,
          .started_at = DiscussionTimestamp(1700000000000),
      },
  };

  DiscussionLiveProgress const progress{
      .attempt_id = 1U,
      .current_activity = "run_command: rg -n discussion",
      .recent_activities = {"view_file: discussion/discussion.h", "run_command: rg -n discussion"},
      .updated_at = DiscussionTimestamp(1700000012000),
      .step_count = 2U,
  };

  std::optional<std::string> const detail_json = serialize_discussion_detail_event(
      disc, std::nullopt, false, static_cast<std::size_t>(60U) * 1024U, progress);
  if (!detail_json.has_value()) {
    FAIL() << "expected detail json";
    return;
  }
  discussion_wire::DiscussionDetailEvent detail_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*detail_json, &detail_msg).ok());
  EXPECT_EQ(detail_msg.discussion().active_turn_started_at_ms(), 1700000000000);
  EXPECT_EQ(detail_msg.discussion().live_step_count(), 2U);
  EXPECT_EQ(detail_msg.discussion().live_activity(), "run_command: rg -n discussion");
  ASSERT_EQ(detail_msg.discussion().live_recent_activities_size(), 2);

  std::optional<std::string> const progress_json =
      serialize_discussion_progress_event(disc, progress);
  if (!progress_json.has_value()) {
    FAIL() << "expected progress json";
    return;
  }
  discussion_wire::DiscussionProgressEvent prog_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*progress_json, &prog_msg).ok());
  EXPECT_EQ(prog_msg.event(), "discussionProgress");
  EXPECT_EQ(prog_msg.discussion_id(), "disc-live");
  EXPECT_EQ(prog_msg.active_turn_started_at_ms(), 1700000000000);
  EXPECT_EQ(prog_msg.live_step_count(), 2U);
  EXPECT_EQ(prog_msg.live_activity(), "run_command: rg -n discussion");
  ASSERT_EQ(prog_msg.live_recent_activities_size(), 2);
}

TEST(WorkspaceParentWireTest, ParsesSynthesisCreateActionAndSerializesSynthesisDetail) {
  std::optional<BrowserDiscussionActionPayload> const create_action = parse_browser_discussion_action(
      R"({"action":"create","topic":"Fast synthesis","workspacePath":"/tmp/repo",)"
      R"("mode":"synthesis","managerProvider":"codex","participants":["antigravity","claude"]})");
  if (!create_action.has_value()) {
    FAIL() << "expected create action to parse";
    return;
  }
  EXPECT_EQ(create_action->action, "create");
  EXPECT_EQ(create_action->mode, "synthesis");
  EXPECT_EQ(create_action->manager_provider, "codex");
  EXPECT_EQ(create_action->participants, (std::vector<std::string>{"antigravity", "claude"}));

  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-synth-wire"),
          .topic = "Synthesis wire fields",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CLAUDE_CODE},
          .mode = DiscussionMode::SYNTHESIS,
          .manager_provider = AgentProvider::CODEX,
      },
      DiscussionTimestamp(1700000000000));
  std::vector<DiscussionDispatchPlan> const fanout = next_discussion_dispatches(disc);
  ASSERT_EQ(fanout.size(), 2U);
  mark_turns_dispatched(disc, fanout, DiscussionTimestamp(1700000001000));

  std::optional<std::string> const working_json =
      serialize_discussion_detail_event(disc, std::nullopt, false);
  if (!working_json.has_value()) {
    FAIL() << "expected working detail JSON";
    return;
  }
  discussion_wire::DiscussionDetailEvent working_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*working_json, &working_msg).ok());
  EXPECT_EQ(working_msg.discussion().mode(), "synthesis");
  EXPECT_EQ(working_msg.discussion().mode_label(), "Synthesis");
  EXPECT_EQ(working_msg.discussion().manager_provider(), "codex");
  EXPECT_EQ(working_msg.discussion().manager_provider_label(), "Codex");
  ASSERT_EQ(working_msg.discussion().active_turns_size(), 2);
  EXPECT_EQ(working_msg.discussion().active_turns(0).provider(), "antigravity");
  EXPECT_EQ(working_msg.discussion().active_turns(0).role(), "contributor");
  EXPECT_EQ(working_msg.discussion().active_turns(1).provider(), "claude");
  EXPECT_EQ(working_msg.discussion().active_turns(1).role(), "contributor");
  // Legacy scalar fields mirror active_turns[0].
  EXPECT_EQ(working_msg.discussion().active_turn_provider(), "antigravity");
  EXPECT_EQ(working_msg.discussion().active_turn_role(), "contributor");
  EXPECT_EQ(working_msg.discussion().active_turn_started_at_ms(), 1700000001000);

  // Synthesized settled status exposes handoffEligible == true.
  disc.state = AgentSessionState::UNREAD_FINISHED;
  disc.burst_in_progress = false;
  disc.active_turns.clear();
  disc.resolution_status = DiscussionResolutionStatus::SYNTHESIZED;
  disc.current_brief = "Synthesized executive brief.";
  std::optional<std::string> const settled_json =
      serialize_discussion_detail_event(disc, std::nullopt, false);
  if (!settled_json.has_value()) {
    FAIL() << "expected settled detail JSON";
    return;
  }
  discussion_wire::DiscussionDetailEvent settled_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*settled_json, &settled_msg).ok());
  EXPECT_EQ(settled_msg.discussion().resolution_status(), "synthesized");
  EXPECT_EQ(settled_msg.discussion().resolution_label(), "Synthesized");
  EXPECT_TRUE(settled_msg.discussion().handoff_eligible());
}

TEST(WorkspaceParentWireTest, ParsesAutopilotActionsAndSerializesAutopilotDetail) {
  std::optional<BrowserDiscussionActionPayload> const create_action =
      parse_browser_discussion_action(
          R"({"action":"create","topic":"Autopilot task","workspacePath":"/tmp/repo",)"
          R"("mode":"synthesis","managerProvider":"antigravity",)"
          R"("participants":["antigravity","codex"],"autopilot":true,)"
          R"("autopilotImplementer":"codex"})");
  if (!create_action.has_value()) {
    FAIL() << "expected create action to parse";
    return;
  }
  EXPECT_EQ(create_action->autopilot, std::optional<bool>(true));
  EXPECT_EQ(create_action->autopilot_implementer, std::optional<std::string>("codex"));

  std::optional<BrowserDiscussionActionPayload> const set_action = parse_browser_discussion_action(
      R"({"action":"setAutopilot","discussionId":"disc-1","autopilot":false,)"
      R"("autopilotImplementer":""})");
  if (!set_action.has_value()) {
    FAIL() << "expected setAutopilot action to parse";
    return;
  }
  EXPECT_EQ(set_action->action, "setAutopilot");
  EXPECT_EQ(set_action->autopilot, std::optional<bool>(false));
  EXPECT_EQ(set_action->autopilot_implementer, std::optional<std::string>(""));

  Discussion disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-auto-wire"),
          .topic = "Autopilot wire detail",
          .location =
              DiscussionLocation{
                  .tray_key = "worktree:/tmp/repo",
                  .tray_label = "repo",
                  .workspace_path = "/tmp/repo",
                  .is_git_repository = true,
              },
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::SYNTHESIS,
          .manager_provider = AgentProvider::ANTIGRAVITY,
          .autopilot_enabled = true,
          .autopilot_implementer_provider = AgentProvider::CODEX,
      },
      DiscussionTimestamp(1700000000000));

  std::optional<std::string> const json =
      serialize_discussion_detail_event(disc, std::nullopt, false);
  if (!json.has_value()) {
    FAIL() << "expected detail JSON";
    return;
  }
  discussion_wire::DiscussionDetailEvent msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*json, &msg).ok());
  EXPECT_TRUE(msg.discussion().autopilot_enabled());
  EXPECT_EQ(msg.discussion().autopilot_implementer_provider(), "codex");
  EXPECT_EQ(msg.discussion().autopilot_implementer_provider_label(), "Codex");
  EXPECT_EQ(msg.discussion().autopilot_effective_implementer_provider(), "codex");
  EXPECT_EQ(msg.discussion().autopilot_effective_implementer_provider_label(), "Codex");

  // Auto implementer falls back to manager_provider in Synthesis mode.
  disc.autopilot_implementer_provider = std::nullopt;
  std::optional<std::string> const auto_json =
      serialize_discussion_detail_event(disc, std::nullopt, false);
  if (!auto_json.has_value()) {
    FAIL() << "expected auto detail JSON";
    return;
  }
  discussion_wire::DiscussionDetailEvent auto_msg;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(*auto_json, &auto_msg).ok());
  EXPECT_TRUE(auto_msg.discussion().autopilot_enabled());
  EXPECT_FALSE(auto_msg.discussion().has_autopilot_implementer_provider());
  EXPECT_EQ(auto_msg.discussion().autopilot_effective_implementer_provider(), "antigravity");
  EXPECT_EQ(auto_msg.discussion().autopilot_effective_implementer_provider_label(), "Agy");
}

}  // namespace
}  // namespace moe::parent
