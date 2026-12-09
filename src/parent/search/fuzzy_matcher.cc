#include "src/parent/search/fuzzy_matcher.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace moe::parent {
namespace {

constexpr int NEG_INF = std::numeric_limits<int>::min() / 4;

unsigned char to_lower_ascii(unsigned char const c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

bool is_boundary_char(char const c) noexcept {
  return c == '/' || c == '\\' || c == '_' || c == '-' || c == '.' || c == ' ';
}

}  // namespace

std::optional<int> fuzzy_match_path_score(std::string_view const query,
                                          std::string_view const candidate) {
  if (query.empty()) {
    return 0;
  }
  if (candidate.empty() || query.size() > candidate.size()) {
    return std::nullopt;
  }

  // Fast subsequence rejection before scoring.
  std::size_t q_check = 0U;
  for (std::size_t c_idx = 0U; c_idx < candidate.size() && q_check < query.size(); ++c_idx) {
    if (to_lower_ascii(static_cast<unsigned char>(query[q_check])) ==
        to_lower_ascii(static_cast<unsigned char>(candidate[c_idx]))) {
      ++q_check;
    }
  }
  if (q_check != query.size()) {
    return std::nullopt;
  }

  std::size_t const n = candidate.size();
  std::size_t const m = query.size();
  std::size_t const last_slash = candidate.find_last_of('/');
  std::size_t const basename_start = (last_slash == std::string_view::npos) ? 0U : last_slash + 1U;

  std::vector<int> pos_bonus(n, 10);
  for (std::size_t c_idx = 0U; c_idx < n; ++c_idx) {
    auto const c_char = static_cast<unsigned char>(candidate[c_idx]);
    int bonus = 10;
    if (c_idx == basename_start) {
      bonus += 24;
    } else if (c_idx > basename_start) {
      bonus += 6;
    }
    if (c_idx == 0U || is_boundary_char(candidate[c_idx - 1U])) {
      bonus += 14;
    } else if (std::isupper(c_char) != 0 &&
               std::islower(static_cast<unsigned char>(candidate[c_idx - 1U])) != 0) {
      bonus += 10;
    }
    pos_bonus[c_idx] = bonus;
  }

  std::vector<int> prev_end(n, NEG_INF);
  std::vector<int> prev_prefix_max(n, NEG_INF);
  std::vector<int> cur_end(n, NEG_INF);

  for (std::size_t q_idx = 0U; q_idx < m; ++q_idx) {
    auto const q_char = static_cast<unsigned char>(query[q_idx]);
    unsigned char const q_lower = to_lower_ascii(q_char);
    std::ranges::fill(cur_end, NEG_INF);

    for (std::size_t c_idx = q_idx; c_idx < n; ++c_idx) {
      auto const c_char = static_cast<unsigned char>(candidate[c_idx]);
      if (to_lower_ascii(c_char) != q_lower) {
        continue;
      }
      int const char_score = pos_bonus[c_idx] + (q_char == c_char ? 2 : 0);
      if (q_idx == 0U) {
        cur_end[c_idx] = char_score;
      } else {
        int best_prev = prev_prefix_max[c_idx - 1U];
        if (prev_end[c_idx - 1U] > NEG_INF) {
          best_prev = std::max(best_prev, prev_end[c_idx - 1U] + 16);
        }
        if (best_prev > NEG_INF) {
          cur_end[c_idx] = best_prev + char_score;
        }
      }
    }

    int running_max = NEG_INF;
    for (std::size_t c_idx = 0U; c_idx < n; ++c_idx) {
      running_max = std::max(running_max, cur_end[c_idx]);
      prev_prefix_max[c_idx] = running_max;
    }
    prev_end.swap(cur_end);
  }

  int const best_score = prev_prefix_max[n - 1U];
  if (best_score <= NEG_INF) {
    return std::nullopt;
  }

  // Prefer shorter paths when match quality is otherwise equal.
  return best_score - static_cast<int>(n / 4U);
}

}  // namespace moe::parent
