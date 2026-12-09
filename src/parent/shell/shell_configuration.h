#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace moe::parent {

struct EditorIntegrationPaths {
  std::filesystem::path nvim_script;
  std::filesystem::path vim_script;
};

std::filesystem::path configured_home_directory();
std::filesystem::path configured_login_shell();
std::vector<std::string> interactive_shell_command(std::filesystem::path const& shell_path);
std::optional<EditorIntegrationPaths> ensure_editor_integration_scripts();
std::string_view terminal_type_for_child(char const* current_terminal_type);

}  // namespace moe::parent
