#pragma once

#include <string>

namespace moe::bridge {

[[nodiscard]] std::string browser_html();
[[nodiscard]] std::string browser_css();
[[nodiscard]] std::string browser_client_js();
[[nodiscard]] std::string browser_text_selection_js();
[[nodiscard]] std::string browser_side_panels_js();

}  // namespace moe::bridge
