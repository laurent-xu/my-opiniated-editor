#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_picker_model.h"
#include "src/parent/overlay/overlay.h"

namespace moe::parent {

class PathPickerOverlay;

struct AgentPickerDiscussionTarget {
  std::string discussion_id;
};

class AgentSessionOverlay : public Overlay {
 public:
  [[nodiscard]] static std::unique_ptr<AgentSessionOverlay> start(
      std::string fzf_executable, AgentPickerView view, std::vector<AgentSessionPickerRow> rows,
      base::TerminalSize parent_size,
      std::optional<AgentSessionId> const& initial_session_id = std::nullopt,
      std::optional<std::string> custom_prompt = std::nullopt,
      std::optional<AgentPickerDiscussionTarget> const& initial_discussion = std::nullopt);

  AgentSessionOverlay(AgentSessionOverlay const&) = delete;
  AgentSessionOverlay& operator=(AgentSessionOverlay const&) = delete;
  ~AgentSessionOverlay() override;

  void write_input(std::string_view bytes) override;
  [[nodiscard]] bool read_process_output() override;
  [[nodiscard]] bool refresh_process_state() override;
  void resize(base::TerminalSize size) override;
  [[nodiscard]] std::optional<base::FileDescriptor> process_file_descriptor() const override;
  [[nodiscard]] std::string redraw_output() const override;

  void reload(AgentPickerView view, std::vector<AgentSessionPickerRow> rows,
              std::optional<AgentSessionId> const& preferred_session_id = std::nullopt,
              std::optional<std::string> const& preferred_discussion_id = std::nullopt);

  [[nodiscard]] AgentPickerView view() const noexcept { return current_view; }
  [[nodiscard]] bool finished() const noexcept;
  [[nodiscard]] base::TerminalSize available_region_above() const noexcept;
  [[nodiscard]] std::optional<AgentSessionId> selected_session_id() const;
  [[nodiscard]] std::optional<AgentSessionId> highlighted_session_id() const;
  [[nodiscard]] std::optional<std::string> selected_discussion_id() const;
  [[nodiscard]] std::optional<std::string> highlighted_discussion_id() const;

 private:
  AgentSessionOverlay(std::string fzf_executable, AgentPickerView view,
                      std::vector<AgentSessionPickerRow> rows, base::TerminalSize parent_size,
                      std::optional<AgentSessionId> const& initial_session_id,
                      std::optional<std::string> custom_prompt,
                      std::optional<AgentPickerDiscussionTarget> const& initial_discussion);

  void start_picker(std::optional<AgentSessionId> const& preferred_session_id,
                    std::optional<std::string> const& preferred_discussion_id = std::nullopt);

  std::string fzf_path;
  AgentPickerView current_view;
  std::vector<AgentSessionPickerRow> current_rows;
  base::TerminalSize current_size;
  std::optional<std::string> prompt_override;
  std::unique_ptr<PathPickerOverlay> picker;
};

}  // namespace moe::parent
