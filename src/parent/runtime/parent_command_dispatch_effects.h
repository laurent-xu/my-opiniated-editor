#pragma once

#include <optional>
#include <string>

namespace moe::parent {

struct ParentCommandDispatchEffects {
  bool publish_status = false;
  bool redraw = false;
  bool trays_destroyed = false;
  bool output_sources_invalidated = false;
  std::optional<std::string> removed_tray_key = std::nullopt;
};

}  // namespace moe::parent
