#include "src/parent/agent/agent_session_picker_model.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace moe::parent {
namespace {

std::string pad_right(std::string_view const text, std::size_t const width) {
  std::string out(text);
  if (out.size() < width) {
    out.append(width - out.size(), ' ');
  }
  return out;
}

std::string_view archive_reason_label(AgentArchiveReason const reason) {
  switch (reason) {
    case AgentArchiveReason::EXPLICIT:
      return "Archived";
    case AgentArchiveReason::TRAY_REMOVED:
      return "Tray removed";
    case AgentArchiveReason::IDLE_EXPIRED:
      return "Idle >14d";
  }
  return "Archived";
}

std::string_view resume_failure_label(AgentResumeFailureReason const reason) {
  switch (reason) {
    case AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE:
      return "Unavailable: missing history";
    case AgentResumeFailureReason::WORKSPACE_UNAVAILABLE:
      return "Unavailable: missing workspace";
    case AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED:
      return "Unavailable: launch failed";
  }
  return "Unavailable";
}

}  // namespace

std::string format_agent_relative_age_ms(std::int64_t const elapsed_ms) {
  std::int64_t const clamped = std::max<std::int64_t>(0, elapsed_ms);
  std::int64_t const minutes = clamped / 60000;
  if (minutes < 1) {
    return "<1m";
  }
  if (minutes < 60) {
    return std::to_string(minutes) + "m";
  }
  std::int64_t const hours = minutes / 60;
  if (hours < 24) {
    return std::to_string(hours) + "h";
  }
  return std::to_string(hours / 24) + "d";
}

std::vector<AgentSessionPickerRow> build_agent_picker_rows(AgentSessionRuntime const& runtime,
                                                           AgentPickerView const view,
                                                           AgentSessionTimestamp const now) {
  std::vector<AgentSession const*> const sessions = view == AgentPickerView::RECENT
                                                        ? runtime.ordered_active_sessions()
                                                        : runtime.ordered_archived_sessions();
  std::vector<AgentSessionPickerRow> rows;
  rows.reserve(sessions.size());
  for (AgentSession const* const session : sessions) {
    std::string priority_col;
    if (view == AgentPickerView::RECENT) {
      if (std::optional<std::size_t> const rank = runtime.priority_rank(session->id);
          rank.has_value()) {
        priority_col = "P" + std::to_string(*rank);
      }
    }

    std::string line;
    line.append(pad_right(priority_col, 4U));
    line.append(pad_right(agent_state_label(session->state), 10U));
    line.append(pad_right(agent_provider_display_name(session->provider), 8U));
    line.append(pad_right(session->location.tray_label, 18U));
    line.append("pane ");
    line.append(pad_right(std::to_string(session->location.pane_id.value()), 4U));
    line.append(pad_right(
        format_agent_relative_age_ms(now.milliseconds_since_epoch() -
                                     session->last_activity_at.milliseconds_since_epoch()),
        5U));

    if (session->needs_action_reason.has_value()) {
      line.append(agent_needs_action_reason_label(*session->needs_action_reason));
    } else if (session->resume_failure_reason.has_value()) {
      line.append(resume_failure_label(*session->resume_failure_reason));
    } else if (session->archive_reason.has_value()) {
      line.append(archive_reason_label(*session->archive_reason));
    }
    if (session->prompt_snippet.has_value()) {
      line.append("  ");
      line.append(*session->prompt_snippet);
    }
    if (session->provider_session_id.has_value()) {
      line.append("  [");
      line.append(session->provider_session_id->value());
      line.push_back(']');
    }
    if (!session->location.workspace_path.empty()) {
      line.append("  ");
      line.append(session->location.workspace_path.string());
    }

    rows.push_back(AgentSessionPickerRow{
        .id = session->id,
        .display_line = std::move(line),
    });
  }
  return rows;
}

}  // namespace moe::parent
