#pragma once

#include <cstdint>
#include <string_view>

namespace moe::bridge::protocol {

struct BrowserToBridgeMessage {
  enum class Type : std::uint8_t {
    TERMINAL_INPUT,
    RESIZE,
    SWITCH_ANONYMOUS_TRAY,
    TOGGLE_WORKTREE_OVERLAY,
    PANE_INPUT,
    TOGGLE_COMMAND_MODE,
    WORKTREE_PICKER_ACTION,
    OVERLAY_NAVIGATION,
    PANE_ACTION,
    PANE_RESIZE,
    ESCAPE,
    AGENT_ACTION,
    PANE_FOCUS,
    CLIPBOARD_ACTION,
    FILE_SEARCH_ACTION,
    USER_ACTIVITY,
    LEDGER_ACTION,
    DISCUSSION_ACTION,
  };

  Type type;
  std::string_view payload;
};

}  // namespace moe::bridge::protocol
