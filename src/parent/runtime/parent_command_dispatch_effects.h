#pragma once

namespace moe::parent {

struct ParentCommandDispatchEffects {
  bool publish_status = false;
  bool redraw = false;
  bool trays_destroyed = false;
  bool output_sources_invalidated = false;
};

}  // namespace moe::parent
