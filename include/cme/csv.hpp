#pragma once

#include "cme/engine.hpp"

#include <chrono>
#include <cstddef>
#include <iosfwd>
#include <string>

namespace cme {

struct ReplayStats {
    std::size_t lines{};
    std::size_t accepted{};
    std::size_t rejected{};
    std::size_t errors{};
    std::chrono::nanoseconds elapsed{};
};

// Commands:
// ADD,id,gpu,region,quantity,price_micros
// UPDATE,id,gpu,region,available_quantity,price_micros
// REMOVE,id
// SUBMIT,id,gpu,region,quantity,max_price_micros,duration_ms,allow_split
// CANCEL,id
// ADVANCE,milliseconds
[[nodiscard]] auto replay_csv(
    std::istream& input,
    MatchingEngine& engine,
    std::ostream* event_output = nullptr) -> ReplayStats;

}  // namespace cme
