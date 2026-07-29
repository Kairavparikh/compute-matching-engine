#pragma once

#include "cme/scheduler.hpp"

#include <cstdint>
#include <istream>
#include <string>
#include <vector>

namespace cme {

struct TraceMetadata {
    std::string source;
    std::string snapshot;
    std::string capacity_unit{"gpu"};
    bool has_prices{};
    bool has_regions{};
    bool has_latency{};
    bool has_reliability{};
    std::vector<std::string> assumptions;
};

struct TraceDataset {
    TraceMetadata metadata;
    std::vector<Provider> providers;
    std::vector<ScheduledJob> workload;
};

struct AlibabaV2023Options {
    PriceMicros assumed_price_per_gpu_hour{};
    std::string assumed_region{"unknown"};
    std::chrono::milliseconds max_wait{std::chrono::hours(1)};
};

// Imports Alibaba's public cluster-trace-gpu-v2023 node and pod CSV files.
// Capacity and demand are represented in milli-GPU units so GPU-sharing jobs
// retain their original precision.
[[nodiscard]] auto load_alibaba_gpu_v2023(
    std::istream& nodes,
    std::istream& pods,
    const AlibabaV2023Options& options = {}) -> TraceDataset;

}  // namespace cme
