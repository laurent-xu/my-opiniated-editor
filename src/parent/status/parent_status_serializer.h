#pragma once

#include <cstddef>
#include <string>

#include "src/parent/status/parent_pane_view.h"
#include "src/parent/status/parent_status.h"

namespace moe::parent {

inline constexpr std::size_t MAX_PARENT_STATUS_WIRE_BYTES = static_cast<std::size_t>(56U) * 1024U;

[[nodiscard]] std::string serialize_parent_status(ParentStatus const& status);
[[nodiscard]] std::string serialize_parent_status(ParentStatus const& status,
                                                  ParentPaneView const& pane_view);
[[nodiscard]] std::string serialize_parent_status(ParentStatus const& status,
                                                  ParentPaneView const& pane_view,
                                                  ParentPanePreview const& pane_preview);
[[nodiscard]] std::string serialize_parent_status_bounded(
    ParentStatus status, ParentPaneView const& pane_view,
    std::size_t max_bytes = MAX_PARENT_STATUS_WIRE_BYTES);

}  // namespace moe::parent
