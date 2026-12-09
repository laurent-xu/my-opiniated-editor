#pragma once

#include <optional>
#include <string_view>

namespace moe::parent {

// Case-insensitive subsequence fuzzy scorer optimized for file paths.
// Returns std::nullopt if query is not a subsequence of candidate; higher scores rank better.
[[nodiscard]] std::optional<int> fuzzy_match_path_score(std::string_view query,
                                                        std::string_view candidate);

}  // namespace moe::parent
