#include "src/parent/discussion/discussion_turn_parser.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

#include "src/parent/discussion/discussion_id.h"

namespace moe::parent {
namespace {

template <typename T>
T const& require_value(std::optional<T> const& opt) {
  if (!opt.has_value()) {
    throw std::logic_error("expected optional to have value");
  }
  return opt.value();
}

TEST(DiscussionIdentityTest, ValidatesStrongIdentifiers) {
  EXPECT_EQ(DiscussionId("disc-1").value(), "disc-1");
  EXPECT_EQ(CheckpointId("chk-1").value(), "chk-1");
  EXPECT_EQ(SnapshotFingerprint("sha256:abc").value(), "sha256:abc");
  EXPECT_EQ(DecisionPointId("p1").value(), "p1");

  EXPECT_THROW(static_cast<void>(DiscussionId("")), std::invalid_argument);
  EXPECT_THROW(static_cast<void>(CheckpointId("bad\nid")), std::invalid_argument);
  EXPECT_THROW(static_cast<void>(SnapshotFingerprint("bad\tid")), std::invalid_argument);
  EXPECT_THROW(static_cast<void>(DecisionPointId("\x7f")), std::invalid_argument);
}

TEST(DiscussionTurnParserTest, ExtractsCodexLastMessageAndJsonlFallback) {
  ProviderResponseExtraction const from_file = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::CODEX,
      .stdout_bytes = R"({"type":"thread.started","thread_id":"t1"})",
      .stderr_bytes = "",
      .last_message_file_bytes = "Last message from -o file",
  });
  EXPECT_EQ(require_value(from_file.response_text), "Last message from -o file");
  EXPECT_FALSE(from_file.provider_error.has_value());

  std::string const jsonl =
      "{\"type\":\"thread.started\",\"thread_id\":\"t1\"}\n"
      "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"First\"}}\n"
      "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"Final\"}}\n";
  ProviderResponseExtraction const from_jsonl = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::CODEX,
      .stdout_bytes = jsonl,
      .stderr_bytes = "",
      .last_message_file_bytes = std::nullopt,
  });
  EXPECT_EQ(require_value(from_jsonl.response_text), "Final");
}

TEST(DiscussionTurnParserTest, ExtractsAgyStreamJsonAndSoftDenialDiagnostics) {
  std::string const stream_json =
      "{\"event\":\"init\",\"conversation_id\":\"c1\"}\n"
      "{\"event\":\"result\",\"result\":{\"conversation_id\":\"c1\",\"status\":\"SUCCESS\","
      "\"response\":\"Done\\n```json\\n{\\\"verdict\\\":\\\"AGREED\\\"}\\n```\"}}\n";
  ProviderResponseExtraction const incidental = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = stream_json,
      .stderr_bytes = "notice: write_file was soft-denied by policy",
  });
  ASSERT_TRUE(incidental.response_text.has_value());
  EXPECT_TRUE(incidental.tool_denial_detected);
  EXPECT_FALSE(incidental.blocking_tool_denial);
  EXPECT_FALSE(incidental.provider_error.has_value());

  std::string const error_json =
      R"({"conversation_id":"c2","status":"ERROR","response":"","error":"blocked"})";
  ProviderResponseExtraction const blocking = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = error_json,
      .stderr_bytes = "Permission denied for read_file",
  });
  EXPECT_FALSE(blocking.response_text.has_value());
  EXPECT_TRUE(blocking.provider_error.has_value());
  EXPECT_TRUE(blocking.tool_denial_detected);
  EXPECT_TRUE(blocking.blocking_tool_denial);

  // Non-SUCCESS terminal statuses (e.g. INTERRUPTED / WAITING) must be rejected even if response
  // text includes a valid trailer.
  std::string const interrupted_json =
      "{\"event\":\"result\",\"result\":{\"conversation_id\":\"c3\",\"status\":\"INTERRUPTED\","
      "\"response\":\"```json\\n{\\\"verdict\\\":\\\"AGREED\\\"}\\n```\"}}";
  ProviderResponseExtraction const interrupted = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = interrupted_json,
      .stderr_bytes = "",
  });
  EXPECT_FALSE(interrupted.response_text.has_value());
  EXPECT_NE(require_value(interrupted.provider_error).find("INTERRUPTED"), std::string::npos);
}

TEST(DiscussionTurnParserTest, ExtractsClaudeJsonEnvelope) {
  ProviderResponseExtraction const ok = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::CLAUDE_CODE,
      .stdout_bytes = R"({"type":"result","is_error":false,"result":"Hello"})",
      .stderr_bytes = "",
  });
  EXPECT_EQ(require_value(ok.response_text), "Hello");

  ProviderResponseExtraction const err = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::CLAUDE_CODE,
      .stdout_bytes = R"({"type":"result","is_error":true,"result":"Auth required"})",
      .stderr_bytes = "",
  });
  EXPECT_FALSE(err.response_text.has_value());
  EXPECT_EQ(require_value(err.provider_error), "Auth required");
}

TEST(DiscussionTurnParserTest, ParsesLastFencedJsonBlockAndEnforcesValidation) {
  std::string const response = R"(
Here is an example snippet:
```json
{"not_the_trailer": true}
```

Actual summary prose.

```json
{
  "verdict": "pushback",
  "brief": "Use one-shot replay",
  "disputed_decision": "p1",
  "evidence": "src/parent/agent/agent_session.h:74",
  "resolution_condition": "Remove PaneId dependency from queue destination",
  "refs": ["src/parent/agent/agent_session.h:74"],
  "working_assumptions": ["Default to 2 participants"],
  "points": [
    {"point_id": "p1", "revision": 2, "title": "Queue target", "recommendation": "Use tagged variant"}
  ],
  "point_stances": [
    {"point_id": "p1", "revision": 2, "stance": "dissent", "rationale": "Prefer separate list", "alternative": "Dedicated list"}
  ],
  "new_points": [
    {"point_id": "p2", "title": "Retry limit", "recommendation": "Cap retries at 1"}
  ],
  "trail": [
    {"title": "t1", "attribution": "Agy -> Codex", "summary": "s1", "source_turns": [1, 2]},
    {"title": "t2", "attribution": "Agy", "summary": "s2", "source_turns": [2]},
    {"title": "t3", "attribution": "Codex", "summary": "s3", "source_turns": [2]},
    {"title": "t4", "attribution": "User", "summary": "s4", "source_turns": [2]},
    {"title": "t5", "attribution": "Agy", "summary": "s5", "source_turns": [2]},
    {"title": "t6-dropped", "attribution": "Agy", "summary": "s6", "source_turns": [2]}
  ]
}
```
)";

  ParsedDiscussionTurnResult const parsed =
      parse_discussion_turn_trailer(AgentProvider::CODEX, response, 2U);
  ASSERT_FALSE(parsed.error.has_value()) << parsed.error.value_or("");
  ParsedDiscussionTurnPayload const& payload = require_value(parsed.payload);
  EXPECT_EQ(payload.verdict, DiscussionTurnVerdict::PUSHBACK);
  EXPECT_EQ(payload.disputed_decision, "p1");
  ASSERT_EQ(payload.points.size(), 1U);
  EXPECT_EQ(payload.points[0].revision, 2U);
  ASSERT_EQ(payload.point_stances.size(), 1U);
  EXPECT_EQ(payload.point_stances[0].stance, DiscussionPointStanceKind::DISSENT);
  EXPECT_EQ(payload.point_stances[0].alternative, "Dedicated list");
  ASSERT_EQ(payload.new_points.size(), 1U);
  EXPECT_EQ(payload.new_points[0].revision, 1U);
  EXPECT_TRUE(payload.new_points[0].outside_signed_off_brief);
  EXPECT_EQ(payload.trail.size(), MAX_DISCUSSION_TRAIL_ITEMS);
}

TEST(DiscussionTurnParserTest, RejectsInvalidPushbackAndEmptyDissentRationale) {
  ParsedDiscussionTurnResult const missing_evidence =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{"verdict":"PUSHBACK","disputed_decision":"p1"}
```)",
                                    2U);
  EXPECT_FALSE(missing_evidence.payload.has_value());
  ASSERT_TRUE(missing_evidence.error.has_value());

  ParsedDiscussionTurnResult const empty_dissent =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict":"AGREED",
  "point_stances":[{"point_id":"p1","revision":1,"stance":"dissent","rationale":"  "}]
}
```)",
                                    2U);
  EXPECT_FALSE(empty_dissent.payload.has_value());
  ASSERT_TRUE(empty_dissent.error.has_value());
}

TEST(DiscussionTurnParserTest, ParsesTerminalTrailerAfterCodeFenceAndNeverFallsBackOnMalformed) {
  // P1: Ordinary fenced C++ example followed by a valid terminal JSON trailer must succeed.
  std::string const with_cpp_example = R"(
Consider this helper:
```cpp
int add(int a, int b) { return a + b; }
```

Looks clean.
```json
{
  "verdict": "AGREED",
  "point_stances": [{"point_id": "p1", "revision": 1, "stance": "support", "rationale": "Simple"}],
  "trail": [],
  "working_assumptions": []
}
```
)";
  ParsedDiscussionTurnResult const ok =
      parse_discussion_turn_trailer(AgentProvider::CODEX, with_cpp_example, 2U);
  ASSERT_FALSE(ok.error.has_value()) << ok.error.value_or("");
  ParsedDiscussionTurnPayload const& ok_payload = require_value(ok.payload);
  EXPECT_EQ(ok_payload.verdict, DiscussionTurnVerdict::AGREED);
  EXPECT_TRUE(ok_payload.has_trail);
  EXPECT_TRUE(ok_payload.trail.empty());
  EXPECT_TRUE(ok_payload.has_working_assumptions);
  EXPECT_TRUE(ok_payload.working_assumptions.empty());

  // P1: Earlier valid AGREED illustration followed by malformed final PUSHBACK must FAIL instead
  // of silently falling back to the earlier AGREED block!
  std::string const earlier_agreed_broken_tail = R"(
Example format:
```json
{"verdict": "AGREED"}
```

Actual verdict:
```json
{"verdict": "PUSHBACK", "broken": [
```
)";
  ParsedDiscussionTurnResult const malformed_tail =
      parse_discussion_turn_trailer(AgentProvider::CODEX, earlier_agreed_broken_tail, 2U);
  EXPECT_FALSE(malformed_tail.payload.has_value());
  ASSERT_TRUE(malformed_tail.error.has_value());

  // Non-whitespace prose after the final fence must also be rejected (trailer must be terminal).
  std::string const non_terminal = R"(
```json
{"verdict": "AGREED"}
```
Trailing text after the block.
)";
  ParsedDiscussionTurnResult const trailing =
      parse_discussion_turn_trailer(AgentProvider::CODEX, non_terminal, 2U);
  EXPECT_FALSE(trailing.payload.has_value());
  ASSERT_TRUE(trailing.error.has_value());
}

TEST(DiscussionTurnParserTest, RejectsDuplicatePointsDuplicateStancesMaxRevAndInvalidTrail) {
  // M2: Duplicate point_id across points.
  ParsedDiscussionTurnResult const dup_points =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict": "PROPOSAL",
  "brief": "Draft",
  "points": [
    {"point_id": "p1", "revision": 1, "title": "A", "recommendation": "X"},
    {"point_id": "p1", "revision": 1, "title": "B", "recommendation": "Y"}
  ]
}
```)",
                                    1U);
  EXPECT_FALSE(dup_points.payload.has_value());
  EXPECT_NE(require_value(dup_points.error).find("duplicate"), std::string::npos);

  // M2: Duplicate point_id across points and new_points.
  ParsedDiscussionTurnResult const overlap_points =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict": "PROPOSAL",
  "brief": "Draft",
  "points": [{"point_id": "p1", "revision": 1, "title": "A", "recommendation": "X"}],
  "new_points": [{"point_id": "p1", "title": "B", "recommendation": "Y"}]
}
```)",
                                    1U);
  EXPECT_FALSE(overlap_points.payload.has_value());

  // M2: Duplicate stance key in single response.
  ParsedDiscussionTurnResult const dup_stances =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict": "AGREED",
  "point_stances": [
    {"point_id": "p1", "revision": 1, "stance": "dissent", "rationale": "No"},
    {"point_id": "p1", "revision": 1, "stance": "support", "rationale": "Yes"}
  ]
}
```)",
                                    2U);
  EXPECT_FALSE(dup_stances.payload.has_value());

  // M2: UINT32_MAX revision rejected to prevent overflow.
  ParsedDiscussionTurnResult const max_rev =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict": "PROPOSAL",
  "brief": "Draft",
  "points": [{"point_id": "p1", "revision": 4294967295, "title": "A", "recommendation": "X"}]
}
```)",
                                    1U);
  EXPECT_FALSE(max_rev.payload.has_value());

  // M4: Trail item with missing attribution or future source turn must be rejected.
  ParsedDiscussionTurnResult const empty_attr =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict": "AGREED",
  "trail": [{"title": "T", "attribution": "   ", "summary": "S", "source_turns": [1]}]
}
```)",
                                    2U);
  EXPECT_FALSE(empty_attr.payload.has_value());

  ParsedDiscussionTurnResult const future_turn =
      parse_discussion_turn_trailer(AgentProvider::CODEX, R"(```json
{
  "verdict": "AGREED",
  "trail": [{"title": "T", "attribution": "Codex", "summary": "S", "source_turns": [9]}]
}
```)",
                                    2U);
  EXPECT_FALSE(future_turn.payload.has_value());

  // M6: Operational hard_block_kind parses cleanly and invalid values fail.
  ParsedDiscussionTurnResult const op_block =
      parse_discussion_turn_trailer(AgentProvider::ANTIGRAVITY, R"(```json
{
  "verdict": "PUSHBACK",
  "hard_blocked": true,
  "hard_block_kind": "operational",
  "hard_block_reason": "Read denied"
}
```)",
                                    1U);
  ASSERT_FALSE(op_block.error.has_value()) << op_block.error.value_or("");
  EXPECT_EQ(require_value(op_block.payload).hard_block_kind, DiscussionHardBlockKind::OPERATIONAL);
}

TEST(DiscussionTurnParserTest, CodexTurnFailedPrecedenceAndAgyStructuredStepToolDenial) {
  // P4: Codex turn.failed after an earlier agent_message takes precedence even with -o file!
  std::string const failed_jsonl =
      "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"Partial\"}}\n"
      "{\"type\":\"turn.failed\",\"message\":\"rate limit exceeded\"}\n";
  ProviderResponseExtraction const codex_failed = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::CODEX,
      .stdout_bytes = failed_jsonl,
      .stderr_bytes = "",
      .last_message_file_bytes = "Stale partial file",
  });
  EXPECT_FALSE(codex_failed.response_text.has_value());
  EXPECT_EQ(require_value(codex_failed.provider_error), "rate limit exceeded");

  // M8: Agy structured step_update TOOL_ERROR detects permission denial without scraping prose.
  std::string const step_denial_jsonl =
      "{\"event\":\"step_update\",\"step_update\":{\"state\":\"ERROR\",\"step_type\":\"tool\","
      "\"tool_name\":\"write_file\",\"tool_info\":{\"name\":\"write_file\",\"error\":"
      "{\"type\":\"TOOL_ERROR\",\"message\":\"Permission denied for write_file(/tmp/a)\"}}}}\n"
      "{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
      "\"response\":\"Done\\n```json\\n{\\\"verdict\\\":\\\"AGREED\\\"}\\n```\"}}\n";
  ProviderResponseExtraction const agy_step = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = step_denial_jsonl,
      .stderr_bytes = "",
  });
  ASSERT_TRUE(agy_step.response_text.has_value());
  EXPECT_TRUE(agy_step.tool_denial_detected);
  EXPECT_FALSE(agy_step.blocking_tool_denial);
  EXPECT_NE(agy_step.stderr_diagnostics.find("Permission denied for write_file"),
            std::string::npos);

  // Assistant prose mentioning "permission denied" must NOT trigger tool_denial_detected!
  std::string const prose_only_jsonl =
      "{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
      "\"response\":\"We should handle permission denied errors cleanly.\\n"
      "```json\\n{\\\"verdict\\\":\\\"AGREED\\\"}\\n```\"}}\n";
  ProviderResponseExtraction const agy_prose = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = prose_only_jsonl,
      .stderr_bytes = "",
  });
  ASSERT_TRUE(agy_prose.response_text.has_value());
  EXPECT_FALSE(agy_prose.tool_denial_detected);

  // P4: Truncated Agy stream recovers terminal result from complete stdout_tail_lines.
  std::string const truncated_head = "{\"event\":\"init\",\"conversation_id\":\"c1\"}\n";
  std::string const tail_result =
      "{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\",\"response\":\"Recovered\"}}\n";
  ProviderResponseExtraction const agy_tail = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = truncated_head,
      .stderr_bytes = "",
      .last_message_file_bytes = std::nullopt,
      .stdout_tail_lines = tail_result,
      .stdout_truncated = true,
      .stdout_oversized_line = false,
  });
  EXPECT_EQ(require_value(agy_tail.response_text), "Recovered");

  // P2: extract_prose_before_terminal_fence strips broken trailing fence while preserving prose.
  EXPECT_EQ(extract_prose_before_terminal_fence("Main analysis.\n```json\n{\"broken\": [\n```"),
            "Main analysis.");
}

TEST(DiscussionTurnParserTest, OversizedJsonlEventsFailClosedUnlessFollowedByVerifiedTerminal) {
  // R8: Earlier Codex assistant message + oversized terminal event -> MUST fail closed instead of
  // returning the stale earlier assistant message or -o file!
  std::string const stale_head =
      "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"Stale\"}}\n";
  ProviderResponseExtraction const codex_uncertain =
      extract_provider_response(ProviderResponseInput{
          .provider = AgentProvider::CODEX,
          .stdout_bytes = stale_head,
          .stderr_bytes = "",
          .last_message_file_bytes = "Stale file",
          .stdout_tail_lines = "",
          .stdout_truncated = true,
          .stdout_oversized_line = true,
          .stdout_tail_lines_after_oversized = 0U,
      });
  EXPECT_FALSE(codex_uncertain.response_text.has_value());
  ASSERT_TRUE(codex_uncertain.provider_error.has_value());

  // R8: Oversized intermediate Codex event followed by fresh agent_message + turn.completed ->
  // succeeds with the verified post-oversized outcome!
  std::string const post_tail =
      "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"Fresh\"}}\n"
      "{\"type\":\"turn.completed\"}\n";
  ProviderResponseExtraction const codex_verified = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::CODEX,
      .stdout_bytes = stale_head,
      .stderr_bytes = "",
      .last_message_file_bytes = std::nullopt,
      .stdout_tail_lines = post_tail,
      .stdout_truncated = true,
      .stdout_oversized_line = true,
      .stdout_tail_lines_after_oversized = 2U,
  });
  EXPECT_FALSE(codex_verified.provider_error.has_value());
  EXPECT_EQ(require_value(codex_verified.response_text), "Fresh");

  // R8: Earlier Agy result followed by oversized event -> fails closed; oversized intermediate
  // event followed by terminal SUCCESS result -> succeeds!
  std::string const agy_result =
      "{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\",\"response\":\"Done\"}}\n";
  ProviderResponseExtraction const agy_uncertain = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = agy_result,
      .stderr_bytes = "",
      .last_message_file_bytes = std::nullopt,
      .stdout_tail_lines = "",
      .stdout_truncated = false,
      .stdout_oversized_line = true,
      .stdout_tail_lines_after_oversized = 0U,
  });
  EXPECT_FALSE(agy_uncertain.response_text.has_value());
  ASSERT_TRUE(agy_uncertain.provider_error.has_value());

  ProviderResponseExtraction const agy_verified = extract_provider_response(ProviderResponseInput{
      .provider = AgentProvider::ANTIGRAVITY,
      .stdout_bytes = "",
      .stderr_bytes = "",
      .last_message_file_bytes = std::nullopt,
      .stdout_tail_lines = agy_result,
      .stdout_truncated = true,
      .stdout_oversized_line = true,
      .stdout_tail_lines_after_oversized = 1U,
  });
  EXPECT_FALSE(agy_verified.provider_error.has_value());
  EXPECT_EQ(require_value(agy_verified.response_text), "Done");
}

TEST(DiscussionTurnParserTest, SanitizesInvalidUtf8ProseBeforeValidJsonTrailer) {
  std::string raw_response = "Valid prefix ";
  raw_response.push_back(static_cast<char>(0xFF));
  raw_response.push_back(static_cast<char>(0xFE));
  raw_response.push_back(static_cast<char>(0x80));
  raw_response.push_back('\0');
  raw_response += " valid utf8 \xC3\xA9 suffix\n```json\n{\"verdict\":\"AGREED\"}\n```";

  ParsedDiscussionTurnResult const parsed =
      parse_discussion_turn_trailer(AgentProvider::CODEX, raw_response, 1U);
  ASSERT_TRUE(parsed.payload.has_value()) << parsed.error.value_or("");
  ParsedDiscussionTurnPayload const& payload = require_value(parsed.payload);
  EXPECT_EQ(payload.verdict, DiscussionTurnVerdict::AGREED);
  EXPECT_NE(payload.prose.find("Valid prefix"), std::string::npos);
  EXPECT_NE(payload.prose.find("valid utf8 \xC3\xA9 suffix"), std::string::npos);
  EXPECT_EQ(payload.prose.find(static_cast<char>(0xFF)), std::string::npos);
  EXPECT_EQ(payload.prose.find('\0'), std::string::npos);
}

TEST(DiscussionTurnParserTest, ParsesLiveProgressUpdatesForAgyAndCodexStreams) {
  std::optional<DiscussionLiveProgressUpdate> const agy_init = parse_provider_progress_line(
      AgentProvider::ANTIGRAVITY, R"({"event":"init","conversation_id":"c1"})");
  if (!agy_init.has_value()) {
    FAIL() << "expected agy init progress";
    return;
  }
  EXPECT_EQ(agy_init->summary, "Session initialized");
  EXPECT_FALSE(agy_init->counts_as_step);

  std::optional<DiscussionLiveProgressUpdate> const agy_cmd = parse_provider_progress_line(
      AgentProvider::ANTIGRAVITY,
      R"({"event":"step_update","step_update":{"step_index":2,"state":"ACTIVE","step_type":"tool","tool_name":"run_command","tool_info":{"name":"run_command","parameters":{"CommandLine":"rg -n poll_completed_turns src/"}}}})");
  if (!agy_cmd.has_value()) {
    FAIL() << "expected agy tool progress";
    return;
  }
  EXPECT_EQ(agy_cmd->summary, "run_command: rg -n poll_completed_turns src/");
  EXPECT_TRUE(agy_cmd->counts_as_step);

  std::optional<DiscussionLiveProgressUpdate> const agy_file = parse_provider_progress_line(
      AgentProvider::ANTIGRAVITY,
      R"({"event":"step_update","step_update":{"step_index":3,"state":"ACTIVE","step_type":"tool","tool_name":"view_file","tool_info":{"name":"view_file","parameters":{"AbsolutePath":"/repo/src/parent/discussion/discussion_manager.cc"}}}})");
  if (!agy_file.has_value()) {
    FAIL() << "expected agy file progress";
    return;
  }
  EXPECT_EQ(agy_file->summary, "view_file: discussion/discussion_manager.cc");
  EXPECT_TRUE(agy_file->counts_as_step);

  // Terminal result events must NOT emit live progress (prevents racing turn completion wakeups).
  EXPECT_FALSE(parse_provider_progress_line(
                   AgentProvider::ANTIGRAVITY,
                   R"({"event":"result","result":{"status":"SUCCESS","response":"ok"}})")
                   .has_value());

  std::optional<DiscussionLiveProgressUpdate> const codex_cmd = parse_provider_progress_line(
      AgentProvider::CODEX,
      R"({"type":"item.started","item":{"id":"item_1","type":"command_execution","command":"/run/current-system/sw/bin/zsh -lc 'git diff --stat'","status":"in_progress"}})");
  if (!codex_cmd.has_value()) {
    FAIL() << "expected codex command progress";
    return;
  }
  EXPECT_EQ(codex_cmd->summary, "run: git diff --stat");
  EXPECT_TRUE(codex_cmd->counts_as_step);

  std::optional<DiscussionLiveProgressUpdate> const codex_note = parse_provider_progress_line(
      AgentProvider::CODEX,
      R"({"type":"item.completed","item":{"id":"item_0","type":"agent_message","text":"Inspecting discussion manager hooks.","phase":"commentary"}})");
  if (!codex_note.has_value()) {
    FAIL() << "expected codex commentary progress";
    return;
  }
  EXPECT_EQ(codex_note->summary, "Inspecting discussion manager hooks.");
  EXPECT_TRUE(codex_note->counts_as_step);

  EXPECT_FALSE(parse_provider_progress_line(AgentProvider::CODEX, R"({"type":"turn.completed"})")
                   .has_value());
}

}  // namespace
}  // namespace moe::parent
