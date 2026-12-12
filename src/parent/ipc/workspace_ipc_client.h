#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace moe::parent {

int run_clipboard_copy_command();
int run_clipboard_paste_command();
int run_editor_bridge_command();
[[nodiscard]] std::optional<std::string> register_cli_agent_launch(std::string_view provider);

}  // namespace moe::parent
