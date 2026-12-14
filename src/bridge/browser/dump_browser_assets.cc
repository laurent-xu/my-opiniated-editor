#include <iostream>
#include <span>
#include <string_view>

#include "src/bridge/browser/browser_assets.h"

int main(int argc, char** argv) {
  std::span<char* const> const args(argv, static_cast<std::size_t>(argc));
  if (args.size() != 2U) {
    std::cerr
        << "usage: dump_browser_assets <html|client_js|discussion_js|mobile_html|mobile_js>\n";
    return 2;
  }
  std::string_view const asset = args[1];
  if (asset == "html") {
    std::cout << moe::bridge::browser_html();
    return 0;
  }
  if (asset == "client_js") {
    std::cout << moe::bridge::browser_client_js();
    return 0;
  }
  if (asset == "discussion_js") {
    std::cout << moe::bridge::browser_discussion_js();
    return 0;
  }
  if (asset == "mobile_html") {
    std::cout << moe::bridge::mobile_html();
    return 0;
  }
  if (asset == "mobile_js") {
    std::cout << moe::bridge::mobile_js();
    return 0;
  }
  std::cerr << "unknown asset: " << asset << '\n';
  return 2;
}
