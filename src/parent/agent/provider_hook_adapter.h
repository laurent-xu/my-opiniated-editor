#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "src/parent/agent/agent_lifecycle_event.h"

namespace moe::parent {

struct ProviderHookParseContext {
  AgentSessionId session_id;
  AgentProvider provider;
  AgentSessionTimestamp received_at;
  bool pane_visible;
};

struct ProviderHookParseResult {
  std::optional<ProviderSessionId> provider_session_id;
  std::optional<AgentLifecycleEvent> event;
  std::optional<std::string> error;
  std::optional<std::string> prompt_snippet = std::nullopt;
};

[[nodiscard]] std::optional<ProviderSessionId> extract_provider_session_id(
    AgentProvider provider, std::string_view payload_json);

[[nodiscard]] ProviderHookParseResult parse_provider_hook_payload(
    ProviderHookParseContext const& context, std::string_view payload_json);

}  // namespace moe::parent
