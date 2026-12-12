#include "src/parent/agent/agent_picker_preview.h"

#include <cstddef>
#include <string>
#include <utility>

namespace moe::parent {
namespace {

std::string clear_body_rows(int const total_rows) {
  std::string blank("\x1b[0m");
  for (int row = 1; row < total_rows; ++row) {
    blank += "\x1b[" + std::to_string(row + 1) + ";1H\x1b[2K";
  }
  return blank;
}

std::string format_header(std::string title, int const columns) {
  auto const width = static_cast<std::size_t>(columns);
  if (title.size() > width) {
    title.resize(width);
  } else if (title.size() < width) {
    title.resize(width, ' ');
  }
  return "\x1b[?25l\x1b[1;1H\x1b[48;5;236m\x1b[38;5;252m" + title + "\x1b[0m";
}

}  // namespace

std::string render_agent_picker_preview_surface(AgentPickerPreviewInput const& input) {
  if (input.region.rows <= 0 || input.region.cols <= 0) {
    return {};
  }

  AgentSession const* const session = input.session;
  if (session == nullptr || session->state == AgentSessionState::ARCHIVED ||
      session->state == AgentSessionState::CLOSED) {
    std::string output = clear_body_rows(input.region.rows);
    std::string label = "Agent Preview: ";
    if (session == nullptr) {
      label += "(no active agent selected)";
    } else if (session->state == AgentSessionState::CLOSED) {
      label += std::string(agent_provider_display_name(session->provider)) + " | " +
               session->location.tray_label + " (closed - press Enter to reopen)";
    } else {
      label += std::string(agent_provider_display_name(session->provider)) + " | " +
               session->location.tray_label + " (archived - no live pane)";
    }
    output += format_header(std::move(label), input.region.cols);
    return output;
  }

  if (!input.pane_preview.has_value()) {
    std::string output = clear_body_rows(input.region.rows);
    output += format_header(
        "Agent Preview: " + std::string(agent_provider_display_name(session->provider)) + " | " +
            session->location.tray_label + " (pane closed)",
        input.region.cols);
    return output;
  }

  std::string header = "Preview: " + std::string(agent_provider_display_name(session->provider)) +
                       " | " + std::string(agent_state_label(session->state)) + " | " +
                       session->location.tray_label + " | pane " +
                       std::to_string(session->location.pane_id.value());
  if (session->prompt_snippet.has_value()) {
    header += " | " + *session->prompt_snippet;
  }
  return *input.pane_preview + format_header(std::move(header), input.region.cols);
}

}  // namespace moe::parent
