#include "src/parent/agent/agent_session_overlay.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "src/parent/overlay/path_picker_overlay.h"

namespace moe::parent {
namespace {

std::string prompt_for_view(AgentPickerView const view) {
  return view == AgentPickerView::RECENT ? "Agents [Recent | Tab: Archive]> "
                                         : "Agents [Archive | Tab: Recent]> ";
}

std::string placeholder_for_view(AgentPickerView const view) {
  return view == AgentPickerView::RECENT ? "(no recent agent sessions)"
                                         : "(no archived agent sessions)";
}

std::size_t index_for_target(std::vector<AgentSessionPickerRow> const& rows,
                             std::optional<AgentSessionId> const& session_id,
                             std::optional<std::string> const& discussion_id) {
  if (session_id.has_value()) {
    for (std::size_t index = 0U; index < rows.size(); ++index) {
      if (rows[index].id == *session_id) {
        return index;
      }
    }
  }
  if (discussion_id.has_value()) {
    for (std::size_t index = 0U; index < rows.size(); ++index) {
      if (rows[index].discussion_id == *discussion_id) {
        return index;
      }
    }
  }
  return 0U;
}

}  // namespace

std::unique_ptr<AgentSessionOverlay> AgentSessionOverlay::start(
    std::string fzf_executable, AgentPickerView const view, std::vector<AgentSessionPickerRow> rows,
    base::TerminalSize const parent_size, std::optional<AgentSessionId> const& initial_session_id,
    std::optional<std::string> custom_prompt,
    std::optional<AgentPickerDiscussionTarget> const& initial_discussion) {
  return std::unique_ptr<AgentSessionOverlay>(
      new AgentSessionOverlay(std::move(fzf_executable), view, std::move(rows), parent_size,
                              initial_session_id, std::move(custom_prompt), initial_discussion));
}

AgentSessionOverlay::AgentSessionOverlay(
    std::string fzf_executable, AgentPickerView const view, std::vector<AgentSessionPickerRow> rows,
    base::TerminalSize const parent_size, std::optional<AgentSessionId> const& initial_session_id,
    std::optional<std::string> custom_prompt,
    std::optional<AgentPickerDiscussionTarget> const& initial_discussion)
    : fzf_path(std::move(fzf_executable)),
      current_view(view),
      current_rows(std::move(rows)),
      current_size(parent_size),
      prompt_override(std::move(custom_prompt)) {
  std::optional<std::string> const discussion_id =
      initial_discussion.has_value() ? std::optional<std::string>(initial_discussion->discussion_id)
                                     : std::nullopt;
  start_picker(initial_session_id, discussion_id);
}

AgentSessionOverlay::~AgentSessionOverlay() = default;

void AgentSessionOverlay::start_picker(std::optional<AgentSessionId> const& preferred_session_id,
                                       std::optional<std::string> const& preferred_discussion_id) {
  std::vector<std::filesystem::path> candidates;
  if (current_rows.empty()) {
    candidates.emplace_back(placeholder_for_view(current_view));
  } else {
    candidates.reserve(current_rows.size());
    for (AgentSessionPickerRow const& row : current_rows) {
      candidates.emplace_back(row.display_line);
    }
  }
  std::size_t const initial_index =
      index_for_target(current_rows, preferred_session_id, preferred_discussion_id);
  std::string const prompt = prompt_override.has_value()
                                 ? *prompt_override + (current_view == AgentPickerView::RECENT
                                                           ? " [Recent | Tab: Archive]> "
                                                           : " [Archive | Tab: Recent]> ")
                                 : prompt_for_view(current_view);
  picker = PathPickerOverlay::start(fzf_path, candidates, prompt, current_size, initial_index);
}

void AgentSessionOverlay::write_input(std::string_view const bytes) {
  if (picker != nullptr) {
    picker->write_input(bytes);
  }
}

bool AgentSessionOverlay::read_process_output() {
  return picker != nullptr && picker->read_process_output();
}

bool AgentSessionOverlay::refresh_process_state() {
  return picker != nullptr && picker->refresh_process_state();
}

void AgentSessionOverlay::resize(base::TerminalSize const size) {
  current_size = size;
  if (picker != nullptr) {
    picker->resize(size);
  }
}

std::optional<base::FileDescriptor> AgentSessionOverlay::process_file_descriptor() const {
  return picker != nullptr ? picker->process_file_descriptor() : std::nullopt;
}

std::string AgentSessionOverlay::redraw_output() const {
  return picker != nullptr ? picker->redraw_output() : std::string{};
}

void AgentSessionOverlay::reload(AgentPickerView const view,
                                 std::vector<AgentSessionPickerRow> rows,
                                 std::optional<AgentSessionId> const& preferred_session_id,
                                 std::optional<std::string> const& preferred_discussion_id) {
  std::optional<AgentSessionId> keep_session;
  std::optional<std::string> keep_discussion;
  if (preferred_session_id.has_value()) {
    keep_session = preferred_session_id;
  } else if (preferred_discussion_id.has_value()) {
    keep_discussion = preferred_discussion_id;
  } else {
    keep_session = highlighted_session_id();
    keep_discussion = highlighted_discussion_id();
  }
  current_view = view;
  current_rows = std::move(rows);
  start_picker(keep_session, keep_discussion);
}

bool AgentSessionOverlay::finished() const noexcept {
  return picker != nullptr && picker->finished();
}

base::TerminalSize AgentSessionOverlay::available_region_above() const noexcept {
  return picker != nullptr ? picker->available_region_above()
                           : base::TerminalSize{.rows = 0, .cols = 0};
}

std::optional<AgentSessionId> AgentSessionOverlay::selected_session_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->selected_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return std::nullopt;
  }
  return current_rows[*index].id;
}

std::optional<AgentSessionId> AgentSessionOverlay::highlighted_session_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->highlighted_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return current_rows.front().id;
  }
  return current_rows[*index].id;
}

std::optional<std::string> AgentSessionOverlay::selected_discussion_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->selected_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return std::nullopt;
  }
  return current_rows[*index].discussion_id;
}

std::optional<std::string> AgentSessionOverlay::highlighted_discussion_id() const {
  if (picker == nullptr || current_rows.empty()) {
    return std::nullopt;
  }
  std::optional<std::size_t> const index = picker->highlighted_index();
  if (!index.has_value() || *index >= current_rows.size()) {
    return current_rows.front().discussion_id;
  }
  return current_rows[*index].discussion_id;
}

}  // namespace moe::parent
