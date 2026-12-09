#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_runtime.h"

namespace moe::parent {

enum class AgentPickerView : std::uint8_t {
  RECENT,
  ARCHIVE,
};

struct AgentSessionPickerRow {
  AgentSessionId id;
  std::string display_line;
};

[[nodiscard]] std::string format_agent_relative_age_ms(std::int64_t elapsed_ms);

[[nodiscard]] std::vector<AgentSessionPickerRow> build_agent_picker_rows(
    AgentSessionRuntime const& runtime, AgentPickerView view, AgentSessionTimestamp now);

}  // namespace moe::parent
