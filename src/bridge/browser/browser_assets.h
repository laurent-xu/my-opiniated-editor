#pragma once

#include <string>

namespace moe::bridge {

[[nodiscard]] std::string browser_html();
[[nodiscard]] std::string browser_css();
[[nodiscard]] std::string browser_client_js();
[[nodiscard]] std::string browser_text_selection_js();
[[nodiscard]] std::string browser_mouse_selection_js();
[[nodiscard]] std::string browser_side_panels_js();
[[nodiscard]] std::string browser_ledger_js();
[[nodiscard]] std::string browser_discussion_js();

[[nodiscard]] std::string mobile_html();
[[nodiscard]] std::string mobile_css();
[[nodiscard]] std::string mobile_js();
[[nodiscard]] std::string mobile_manifest();
[[nodiscard]] std::string mobile_service_worker_js();
[[nodiscard]] std::string mobile_icon_png(int size);

}  // namespace moe::bridge
