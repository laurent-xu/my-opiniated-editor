#include "src/parent/agent/provider_hook_adapter.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <variant>

namespace moe::parent {
namespace {

AgentLifecycleEvent const& require_event(ProviderHookParseResult const& result) {
  if (!result.event.has_value()) {
    throw std::logic_error("expected parsed agent lifecycle event");
  }
  return *result.event;
}

TEST(ProviderHookAdapterTest, NormalizesCodexAndClaudeCodeHooks) {
  ProviderHookParseContext const context{
      .session_id = AgentSessionId("s1"),
      .provider = AgentProvider::CLAUDE_CODE,
      .received_at = AgentSessionTimestamp(100),
      .pane_visible = false,
  };

  ProviderHookParseResult const user_prompt = parse_provider_hook_payload(
      context,
      R"({"session_id":"claude-1","hook_event_name":"UserPromptSubmit","prompt":"  Refactor\n  auth middleware  "})");
  ASSERT_TRUE(std::holds_alternative<AgentTurnStarted>(require_event(user_prompt)));
  EXPECT_EQ(user_prompt.prompt_snippet, "Refactor auth middleware");

  ProviderHookParseResult const permission = parse_provider_hook_payload(
      context, R"({"session_id":"claude-1","hook_event_name":"PermissionRequest"})");
  EXPECT_EQ(permission.provider_session_id, ProviderSessionId("claude-1"));
  ASSERT_TRUE(std::holds_alternative<AgentInputRequired>(require_event(permission)));
  EXPECT_EQ(std::get<AgentInputRequired>(require_event(permission)).reason,
            AgentNeedsActionReason::PERMISSION);

  ProviderHookParseResult const stop =
      parse_provider_hook_payload(context, R"({"session_id":"claude-1","hook_event_name":"Stop"})");
  ASSERT_TRUE(std::holds_alternative<AgentTurnCompleted>(require_event(stop)));
  EXPECT_EQ(std::get<AgentTurnCompleted>(require_event(stop)).outcome, AgentTurnOutcome::COMPLETED);
  EXPECT_FALSE(std::get<AgentTurnCompleted>(require_event(stop)).pane_visible);

  ProviderHookParseResult const auth_fail = parse_provider_hook_payload(
      context,
      R"({"session_id":"claude-1","hook_event_name":"StopFailure","error":"authentication_failed"})");
  ASSERT_TRUE(std::holds_alternative<AgentInputRequired>(require_event(auth_fail)));
  EXPECT_EQ(std::get<AgentInputRequired>(require_event(auth_fail)).reason,
            AgentNeedsActionReason::AUTHENTICATION);

  ProviderHookParseResult const struct_auth_fail = parse_provider_hook_payload(
      context,
      R"({"session_id":"claude-1","hook_event_name":"StopFailure","error":{"code":"UNAUTHENTICATED","message":"Token expired"}})");
  ASSERT_TRUE(std::holds_alternative<AgentInputRequired>(require_event(struct_auth_fail)));
  EXPECT_EQ(std::get<AgentInputRequired>(require_event(struct_auth_fail)).reason,
            AgentNeedsActionReason::AUTHENTICATION);

  ProviderHookParseResult const non_auth_fail = parse_provider_hook_payload(
      context,
      R"({"session_id":"claude-1","hook_event_name":"StopFailure","error":"author mismatch"})");
  ASSERT_TRUE(std::holds_alternative<AgentInputRequired>(require_event(non_auth_fail)));
  EXPECT_EQ(std::get<AgentInputRequired>(require_event(non_auth_fail)).reason,
            AgentNeedsActionReason::RECOVERABLE_FAILURE);

  ProviderHookParseContext visible_context = context;
  visible_context.pane_visible = true;
  ProviderHookParseResult const ended = parse_provider_hook_payload(
      visible_context, R"({"session_id":"claude-1","hook_event_name":"SessionEnd"})");
  ASSERT_TRUE(std::holds_alternative<AgentSessionEnded>(require_event(ended)));
  EXPECT_TRUE(std::get<AgentSessionEnded>(require_event(ended)).pane_visible);
}

TEST(ProviderHookAdapterTest, NormalizesAntigravityCamelCaseHooks) {
  ProviderHookParseContext const context{
      .session_id = AgentSessionId("s-agy"),
      .provider = AgentProvider::ANTIGRAVITY,
      .received_at = AgentSessionTimestamp(200),
      .pane_visible = false,
  };

  ProviderHookParseResult const start = parse_provider_hook_payload(
      context,
      R"({"conversationId":"conv-42","hookEventName":"PreInvocation","invocationNum":1,"lastUserInput":"Fix the failing unit test"})");
  EXPECT_EQ(start.provider_session_id, ProviderSessionId("conv-42"));
  EXPECT_EQ(start.prompt_snippet, "Fix the failing unit test");
  EXPECT_TRUE(std::holds_alternative<AgentTurnStarted>(require_event(start)));

  // Background work still running (fullyIdle=false) keeps session Working.
  ProviderHookParseResult const bg_stop = parse_provider_hook_payload(
      context,
      R"({"conversationId":"conv-42","hookEventName":"Stop","terminationReason":"NO_TOOL_CALL","fullyIdle":false})");
  EXPECT_TRUE(std::holds_alternative<AgentActivityObserved>(require_event(bg_stop)));

  ProviderHookParseResult const done_stop = parse_provider_hook_payload(
      context,
      R"({"conversationId":"conv-42","hookEventName":"Stop","terminationReason":"NO_TOOL_CALL","fullyIdle":true})");
  ASSERT_TRUE(std::holds_alternative<AgentTurnCompleted>(require_event(done_stop)));
  EXPECT_EQ(std::get<AgentTurnCompleted>(require_event(done_stop)).outcome,
            AgentTurnOutcome::COMPLETED);

  ProviderHookParseResult const error_stop = parse_provider_hook_payload(
      context,
      R"({"conversationId":"conv-42","hookEventName":"Stop","terminationReason":"ERROR","error":"rate limit"})");
  ASSERT_TRUE(std::holds_alternative<AgentInputRequired>(require_event(error_stop)));
  EXPECT_EQ(std::get<AgentInputRequired>(require_event(error_stop)).reason,
            AgentNeedsActionReason::RECOVERABLE_FAILURE);
}

TEST(ProviderHookAdapterTest, NormalizesCodexAppServerJsonRpc) {
  ProviderHookParseContext const context{
      .session_id = AgentSessionId("s-codex"),
      .provider = AgentProvider::CODEX,
      .received_at = AgentSessionTimestamp(300),
      .pane_visible = true,
  };

  ProviderHookParseResult const approval = parse_provider_hook_payload(
      context,
      R"({"method":"item/commandExecution/requestApproval","params":{"threadId":"thr-7"}})");
  EXPECT_EQ(approval.provider_session_id, ProviderSessionId("thr-7"));
  ASSERT_TRUE(std::holds_alternative<AgentInputRequired>(require_event(approval)));
  EXPECT_EQ(std::get<AgentInputRequired>(require_event(approval)).reason,
            AgentNeedsActionReason::PERMISSION);
}

}  // namespace
}  // namespace moe::parent
