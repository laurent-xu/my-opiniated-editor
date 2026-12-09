#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "src/base/terminal_size.h"

namespace moe::parent {

struct PaneConfig {
  std::vector<std::string> command;
  std::filesystem::path working_directory;
  base::TerminalSize initial_size;
  bool estimate_layout_sizes{true};
  std::optional<std::vector<std::string>> shell_environment = std::nullopt;
};

}  // namespace moe::parent
