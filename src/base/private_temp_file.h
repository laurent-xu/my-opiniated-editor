#pragma once

#include <filesystem>
#include <string_view>

namespace moe::base {

[[nodiscard]] bool is_user_owned_directory(std::filesystem::path const& path);

[[nodiscard]] bool is_path_within_directory(std::filesystem::path const& candidate,
                                            std::filesystem::path const& directory);

[[nodiscard]] std::filesystem::path default_user_private_directory(std::string_view prefix);

[[nodiscard]] std::filesystem::path create_private_temp_file(std::filesystem::path const& directory,
                                                             std::string_view prefix,
                                                             std::string_view bytes);

}  // namespace moe::base
