#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "src/base/terminal_size.h"
#include "src/parent/input/command/parent_input_command.h"
#include "src/parent/pane/pane_id.h"

namespace moe::parent {

inline constexpr std::uint32_t MAX_PANE_VIEW_FRAME_SIZE = 20U * 1024U * 1024U;

struct PaneViewOutput {
  std::string tray_key;
  PaneId pane_id;
  std::string bytes;
};

struct PaneViewInput {
  std::string tray_key;
  PaneId pane_id;
  std::string bytes;
};

struct PaneViewResize {
  std::string tray_key;
  PaneId pane_id;
  base::TerminalSize size;
};

struct PaneViewSyncRequest {
  std::optional<std::string> tray_key;
  std::optional<PaneId> pane_id;
};

struct PaneViewCommand {
  ParentInputCommand command;
};

struct PaneViewAgentAction {
  std::string payload;
};

struct PaneViewFocus {
  std::string tray_key;
  PaneId pane_id;
};

struct PaneViewClipboardAction {
  std::string payload;
};

struct PaneViewClipboardSync {
  std::string payload;
};

struct PaneViewFileSearchAction {
  std::string payload;
};

struct PaneViewUiEvent {
  std::string payload;
};

struct PaneViewLedgerAction {
  std::string payload;
};

struct PaneViewDiscussionAction {
  std::string payload;
};

using PaneViewMessage =
    std::variant<PaneViewOutput, PaneViewInput, PaneViewResize, PaneViewSyncRequest,
                 PaneViewCommand, PaneViewAgentAction, PaneViewFocus, PaneViewClipboardAction,
                 PaneViewClipboardSync, PaneViewFileSearchAction, PaneViewUiEvent,
                 PaneViewLedgerAction, PaneViewDiscussionAction>;

[[nodiscard]] std::string encode_pane_view_frame(PaneViewMessage const& message);
[[nodiscard]] std::optional<PaneViewMessage> decode_pane_view_frame(std::string& buffer);

[[nodiscard]] std::string encode_pane_output_payload(PaneViewOutput const& output);
[[nodiscard]] std::optional<PaneViewInput> decode_pane_input_payload(std::string_view payload);
[[nodiscard]] std::optional<PaneViewResize> decode_pane_resize_payload(std::string_view payload);
[[nodiscard]] std::optional<PaneViewFocus> decode_pane_focus_payload(std::string_view payload);

}  // namespace moe::parent
