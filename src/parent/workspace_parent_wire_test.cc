#include "src/parent/workspace_parent_wire.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/discussion/discussion_reducer.h"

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

  // R3-M1: 20,000 '<' chars expand 6x (\u003c) in protobuf JSON + oversized aux metadata:
  // EVERY serialized transcript page MUST stay <= 60 KiB and reassemble losslessly!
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

  std::string const huge_req_id(2000U, 'q');
  std::string reassembled_angles;
  std::size_t cur_index = 1U;
  std::size_t cur_offset = 0U;
  std::size_t page_count = 0U;
  while (page_count < 20U) {
    DiscussionTranscriptPage const p =
        slice_discussion_transcript(disc, DiscussionTranscriptPageRequest{
                                              .from_index = cur_index,
                                              .from_prose_byte_offset = cur_offset,
                                              .max_turns = 5U,
                                              .max_bytes = static_cast<std::size_t>(48U) * 1024U,
                                          });
    std::optional<std::string> const bounded_page =
        serialize_discussion_transcript_page_event(p, huge_req_id);
    if (!bounded_page.has_value()) {
      FAIL() << "expected bounded transcript page JSON";
      return;
    }
    EXPECT_LE(bounded_page->size(), static_cast<std::size_t>(60U) * 1024U);
    EXPECT_EQ(bounded_page->find(huge_req_id), std::string::npos);
    ASSERT_EQ(p.turns.size(), 1U);
    reassembled_angles.append(p.turns[0].turn.prose);
    ++page_count;
    if (!p.has_more) {
      break;
    }
    cur_index = p.next_index;
    cur_offset = p.next_prose_byte_offset;
  }
  EXPECT_GT(page_count, 1U);
  EXPECT_EQ(reassembled_angles, std::string(20000U, '<'));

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
}

}  // namespace
}  // namespace moe::parent
