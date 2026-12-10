#pragma once

#include <optional>
#include <string>

#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_session.h"

namespace moe::parent {

struct AgentPickerPreviewInput {
  base::TerminalSize region;
  AgentSession const* session = nullptr;
  std::optional<std::string> pane_preview;
};

[[nodiscard]] std::string render_agent_picker_preview_surface(AgentPickerPreviewInput const& input);

}  // namespace moe::parent
