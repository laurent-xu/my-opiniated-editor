#pragma once

#include <string>

#include "src/base/terminal_size.h"
#include "src/parent/terminal/screen/terminal_position.h"
#include "src/parent/tray/tray_id.h"

namespace moe::parent {

struct TrayPreviewRequest {
  TrayId tray_id;
  TerminalPosition origin;
  base::TerminalSize size;
  std::string display_label;
};

}  // namespace moe::parent
