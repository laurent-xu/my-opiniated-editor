#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace moe::base {

using Sha256Digest = std::array<std::uint8_t, 32>;

[[nodiscard]] Sha256Digest sha256(std::string_view input) noexcept;
[[nodiscard]] std::string sha256_hex(std::string_view input);

}  // namespace moe::base
