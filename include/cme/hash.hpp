#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cme {

[[nodiscard]] constexpr auto stable_hash(std::string_view text) noexcept
    -> std::uint64_t {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const auto character : text) {
        hash ^= static_cast<std::uint8_t>(character);
        hash *= 1099511628211ULL;
    }
    return hash;
}

[[nodiscard]] constexpr auto market_hash(
    std::string_view gpu_type,
    std::string_view region) noexcept -> std::uint64_t {
    auto hash = stable_hash(gpu_type);
    hash ^= 0x9e3779b97f4a7c15ULL + stable_hash(region) + (hash << 6U) + (hash >> 2U);
    return hash;
}

}  // namespace cme
