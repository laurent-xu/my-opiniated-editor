#include "src/parent/agent/provider_hook_adapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "google/protobuf/json/json.h"
#include "google/protobuf/struct.pb.h"
#include "src/parent/agent/provider_event_wire.pb.h"

namespace moe::parent {
namespace {

bool parse_envelope(std::string_view const json, agent_wire::ProviderHookEnvelope& envelope,
                    std::string& error) {
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  absl::Status const status = google::protobuf::json::JsonStringToMessage(json, &envelope, options);
  if (!status.ok()) {
    error = std::string(status.message());
    return false;
  }
  return true;
}

std::string lowercase_ascii(std::string_view const value) {
  std::string lowered;
  lowered.reserve(value.size());
  for (unsigned char const character : value) {
    lowered.push_back(static_cast<char>(std::tolower(character)));
  }
  return lowered;
}

bool is_auth_error_string(std::string_view const raw) {
  std::string const value = lowercase_ascii(raw);
  return value == "authentication_failed" || value == "oauth_org_not_allowed" ||
         value == "billing_error" || value.find("authentication") != std::string::npos ||
         value.find("unauthenticated") != std::string::npos ||
         value.find("unauthorized") != std::string::npos ||
         value.find("oauth") != std::string::npos || value.find("api_key") != std::string::npos ||
         value.find("api key") != std::string::npos;
}

bool is_authentication_error(google::protobuf::Value const& error) {
  if (error.kind_case() == google::protobuf::Value::kStringValue) {
    return is_auth_error_string(error.string_value());
  }
  if (error.kind_case() == google::protobuf::Value::kStructValue) {
    constexpr std::array<char const*, 5> AUTH_KEYS = {"code", "type", "reason", "message", "error"};
    auto const& fields = error.struct_value().fields();
    for (char const* const key : AUTH_KEYS) {
      auto const iterator = fields.find(key);
      if (iterator != fields.end() &&
          iterator->second.kind_case() == google::protobuf::Value::kStringValue &&
          is_auth_error_string(iterator->second.string_value())) {
        return true;
      }
    }
  }
  return false;
}

bool has_non_empty_error(google::protobuf::Value const& error) {
  if (error.kind_case() == google::protobuf::Value::kStringValue) {
    return !error.string_value().empty();
  }
  return error.kind_case() == google::protobuf::Value::kStructValue &&
         !error.struct_value().fields().empty();
}

std::optional<std::string_view> find_string_field(google::protobuf::Struct const& object,
                                                  std::string const& key) {
  auto const iterator = object.fields().find(key);
  if (iterator == object.fields().end() ||
      iterator->second.kind_case() != google::protobuf::Value::kStringValue) {
    return std::nullopt;
  }
  return iterator->second.string_value();
}

std::optional<ProviderSessionId> extract_session_id_from_envelope(
    AgentProvider const provider, agent_wire::ProviderHookEnvelope const& envelope) {
  auto try_id = [](std::string_view const raw) -> std::optional<ProviderSessionId> {
    if (!is_valid_agent_identifier(raw)) {
      return std::nullopt;
    }
    return ProviderSessionId(std::string(raw));
  };

  if (provider == AgentProvider::ANTIGRAVITY) {
    if (auto id = try_id(envelope.conversation_id()); id.has_value()) {
      return id;
    }
    return try_id(envelope.session_id());
  }

  if (auto id = try_id(envelope.session_id()); id.has_value()) {
    return id;
  }
  if (envelope.has_params()) {
    if (auto const thread_id = find_string_field(envelope.params(), "threadId");
        thread_id.has_value()) {
      return try_id(*thread_id);
    }
    if (auto const thread_id = find_string_field(envelope.params(), "thread_id");
        thread_id.has_value()) {
      return try_id(*thread_id);
    }
  }
  return std::nullopt;
}

std::optional<std::string> extract_prompt_snippet_from_envelope(
    AgentProvider const provider, agent_wire::ProviderHookEnvelope const& envelope) {
  if (provider == AgentProvider::ANTIGRAVITY) {
    if (auto snippet = sanitize_agent_prompt_snippet(envelope.last_user_input());
        snippet.has_value()) {
      return snippet;
    }
    return sanitize_agent_prompt_snippet(envelope.prompt());
  }
  if (auto snippet = sanitize_agent_prompt_snippet(envelope.prompt()); snippet.has_value()) {
    return snippet;
  }
  return sanitize_agent_prompt_snippet(envelope.last_user_input());
}

ProviderHookParseResult parse_codex_app_server_method(
    ProviderHookParseContext const& context, agent_wire::ProviderHookEnvelope const& envelope,
    std::optional<ProviderSessionId> provider_session_id) {
  std::string_view const method = envelope.method();
  if (method == "turn/started") {
    return {.provider_session_id = std::move(provider_session_id),
            .event = AgentTurnStarted{.session_id = context.session_id, .at = context.received_at},
            .error = std::nullopt};
  }
  if (method == "item/commandExecution/requestApproval" ||
      method == "item/fileChange/requestApproval") {
    return {.provider_session_id = std::move(provider_session_id),
            .event = AgentInputRequired{.session_id = context.session_id,
                                        .reason = AgentNeedsActionReason::PERMISSION,
                                        .at = context.received_at},
            .error = std::nullopt};
  }
  if (method == "item/tool/requestUserInput") {
    return {.provider_session_id = std::move(provider_session_id),
            .event = AgentInputRequired{.session_id = context.session_id,
                                        .reason = AgentNeedsActionReason::STRUCTURED_INPUT,
                                        .at = context.received_at},
            .error = std::nullopt};
  }
  if (method == "serverRequest/resolved") {
    return {
        .provider_session_id = std::move(provider_session_id),
        .event = AgentInputResolved{.session_id = context.session_id, .at = context.received_at},
        .error = std::nullopt};
  }
  if (method == "turn/completed") {
    AgentTurnOutcome outcome = AgentTurnOutcome::COMPLETED;
    if (envelope.has_params()) {
      if (auto const status = find_string_field(envelope.params(), "status"); status.has_value()) {
        if (*status == "interrupted") {
          outcome = AgentTurnOutcome::INTERRUPTED;
        } else if (*status == "failed") {
          outcome = AgentTurnOutcome::FAILED;
        }
      }
    }
    return {.provider_session_id = std::move(provider_session_id),
            .event = AgentTurnCompleted{.session_id = context.session_id,
                                        .outcome = outcome,
                                        .pane_visible = context.pane_visible,
                                        .at = context.received_at},
            .error = std::nullopt};
  }
  if (method == "thread/started") {
    return {
        .provider_session_id = std::move(provider_session_id),
        .event = AgentActivityObserved{.session_id = context.session_id, .at = context.received_at},
        .error = std::nullopt};
  }
  return {.provider_session_id = std::move(provider_session_id),
          .event = std::nullopt,
          .error = std::nullopt};
}

ProviderHookParseResult parse_antigravity_hook(
    ProviderHookParseContext const& context, agent_wire::ProviderHookEnvelope const& envelope,
    std::optional<ProviderSessionId> provider_session_id) {
  std::string_view const hook = envelope.hook_event_name();
  if (hook == "PreInvocation" || hook == "UserPromptSubmit") {
    return {.provider_session_id = std::move(provider_session_id),
            .event = AgentTurnStarted{.session_id = context.session_id, .at = context.received_at},
            .error = std::nullopt};
  }
  if (hook == "PostToolUse" || hook == "PostInvocation" || hook == "SessionStart") {
    return {
        .provider_session_id = std::move(provider_session_id),
        .event = AgentActivityObserved{.session_id = context.session_id, .at = context.received_at},
        .error = std::nullopt};
  }
  if (hook == "Stop") {
    std::string_view const reason = envelope.termination_reason();
    if (reason == "USER_CANCELED") {
      return {.provider_session_id = std::move(provider_session_id),
              .event = AgentTurnCompleted{.session_id = context.session_id,
                                          .outcome = AgentTurnOutcome::INTERRUPTED,
                                          .pane_visible = context.pane_visible,
                                          .at = context.received_at},
              .error = std::nullopt};
    }
    if (reason == "ERROR" || has_non_empty_error(envelope.error())) {
      AgentNeedsActionReason const action_reason =
          is_authentication_error(envelope.error()) ? AgentNeedsActionReason::AUTHENTICATION
                                                    : AgentNeedsActionReason::RECOVERABLE_FAILURE;
      return {.provider_session_id = std::move(provider_session_id),
              .event = AgentInputRequired{.session_id = context.session_id,
                                          .reason = action_reason,
                                          .at = context.received_at},
              .error = std::nullopt};
    }
    if (envelope.has_fully_idle() && !envelope.fully_idle()) {
      return {.provider_session_id = std::move(provider_session_id),
              .event = AgentActivityObserved{.session_id = context.session_id,
                                             .at = context.received_at},
              .error = std::nullopt};
    }
    return {.provider_session_id = std::move(provider_session_id),
            .event = AgentTurnCompleted{.session_id = context.session_id,
                                        .outcome = AgentTurnOutcome::COMPLETED,
                                        .pane_visible = context.pane_visible,
                                        .at = context.received_at},
            .error = std::nullopt};
  }
  return {.provider_session_id = std::move(provider_session_id),
          .event = std::nullopt,
          .error = std::nullopt};
}

}  // namespace

std::optional<ProviderSessionId> extract_provider_session_id(AgentProvider const provider,
                                                             std::string_view const payload_json) {
  agent_wire::ProviderHookEnvelope envelope;
  std::string error;
  if (!parse_envelope(payload_json, envelope, error)) {
    return std::nullopt;
  }
  return extract_session_id_from_envelope(provider, envelope);
}

ProviderHookParseResult parse_provider_hook_payload(ProviderHookParseContext const& context,
                                                    std::string_view const payload_json) {
  agent_wire::ProviderHookEnvelope envelope;
  std::string parse_error;
  if (!parse_envelope(payload_json, envelope, parse_error)) {
    return {.provider_session_id = std::nullopt,
            .event = std::nullopt,
            .error = "invalid provider hook event: " + parse_error};
  }

  std::optional<ProviderSessionId> provider_session_id =
      extract_session_id_from_envelope(context.provider, envelope);
  std::optional<std::string> prompt_snippet =
      extract_prompt_snippet_from_envelope(context.provider, envelope);

  auto finish = [&prompt_snippet](ProviderHookParseResult result) -> ProviderHookParseResult {
    result.prompt_snippet = std::move(prompt_snippet);
    return result;
  };

  if (context.provider == AgentProvider::ANTIGRAVITY) {
    return finish(parse_antigravity_hook(context, envelope, std::move(provider_session_id)));
  }

  if (!envelope.method().empty() && context.provider == AgentProvider::CODEX) {
    return finish(parse_codex_app_server_method(context, envelope, std::move(provider_session_id)));
  }

  std::string_view const hook = envelope.hook_event_name();
  if (hook == "UserPromptSubmit") {
    return finish(
        {.provider_session_id = std::move(provider_session_id),
         .event = AgentTurnStarted{.session_id = context.session_id, .at = context.received_at},
         .error = std::nullopt});
  }
  if (hook == "PermissionRequest") {
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentInputRequired{.session_id = context.session_id,
                                               .reason = AgentNeedsActionReason::PERMISSION,
                                               .at = context.received_at},
                   .error = std::nullopt});
  }
  if (hook == "Elicitation") {
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentInputRequired{.session_id = context.session_id,
                                               .reason = AgentNeedsActionReason::STRUCTURED_INPUT,
                                               .at = context.received_at},
                   .error = std::nullopt});
  }
  if (hook == "ElicitationResult" || hook == "PermissionDenied" || hook == "PostToolUse" ||
      hook == "PostToolUseFailure") {
    return finish(
        {.provider_session_id = std::move(provider_session_id),
         .event = AgentInputResolved{.session_id = context.session_id, .at = context.received_at},
         .error = std::nullopt});
  }
  if (hook == "Stop") {
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentTurnCompleted{.session_id = context.session_id,
                                               .outcome = AgentTurnOutcome::COMPLETED,
                                               .pane_visible = context.pane_visible,
                                               .at = context.received_at},
                   .error = std::nullopt});
  }
  if (hook == "Interrupt") {
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentTurnCompleted{.session_id = context.session_id,
                                               .outcome = AgentTurnOutcome::INTERRUPTED,
                                               .pane_visible = context.pane_visible,
                                               .at = context.received_at},
                   .error = std::nullopt});
  }
  if (hook == "StopFailure") {
    AgentNeedsActionReason const reason = is_authentication_error(envelope.error())
                                              ? AgentNeedsActionReason::AUTHENTICATION
                                              : AgentNeedsActionReason::RECOVERABLE_FAILURE;
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentInputRequired{.session_id = context.session_id,
                                               .reason = reason,
                                               .at = context.received_at},
                   .error = std::nullopt});
  }
  if (hook == "SessionEnd") {
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentSessionEnded{.session_id = context.session_id,
                                              .pane_visible = context.pane_visible,
                                              .at = context.received_at},
                   .error = std::nullopt});
  }
  if (hook == "SessionStart") {
    return finish({.provider_session_id = std::move(provider_session_id),
                   .event = AgentActivityObserved{.session_id = context.session_id,
                                                  .at = context.received_at},
                   .error = std::nullopt});
  }
  return finish({.provider_session_id = std::move(provider_session_id),
                 .event = std::nullopt,
                 .error = std::nullopt});
}

}  // namespace moe::parent
