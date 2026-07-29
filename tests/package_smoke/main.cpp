#include "cme/engine.hpp"

#include <chrono>

int main() {
    cme::MatchingEngine engine;
    if (!engine.add_provider({
            .id = 1,
            .gpu_type = "H100",
            .region = "us-east",
            .quantity = 8,
            .price_per_gpu_hour = 2'500'000,
        })) {
        return 1;
    }
    const auto result = engine.submit_job({
        .id = 1,
        .gpu_type = "H100",
        .region = "us-east",
        .quantity = 4,
        .max_price_per_gpu_hour = 3'000'000,
        .duration = std::chrono::hours(1),
    });
    return result.accepted() ? 0 : 1;
}
