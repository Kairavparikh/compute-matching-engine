#pragma once

#include "cme/types.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cme {

struct PricingConfig {
    PriceMicros floor_price{1};
    PriceMicros ceiling_price{10'000'000};
    std::uint32_t target_utilization_bps{7'000};
    std::uint32_t demand_weight_bps{5'000};
    std::uint32_t smoothing_bps{8'000};
};

struct MarketSignal {
    std::string gpu_type;
    std::string region;
    PriceMicros base_price{};
    std::uint64_t available_quantity{};
    std::uint64_t total_quantity{};
    std::uint64_t queued_demand{};
};

struct PriceDecision {
    PriceMicros price{};
    std::uint32_t utilization_bps{};
    std::uint32_t demand_pressure_bps{};
};

class DynamicPricingEngine {
public:
    explicit DynamicPricingEngine(PricingConfig config = {});

    [[nodiscard]] auto quote(const MarketSignal& signal) -> PriceDecision;
    void reset();

private:
    PricingConfig config_;
    std::mutex mutex_;
    std::unordered_map<std::string, PriceMicros> previous_prices_;
};

enum class MakerFillSide {
    provider_sells,
    provider_buys
};

struct MarketMakerConfig {
    std::uint32_t spread_bps{200};
    std::uint32_t max_inventory_skew_bps{1'000};
    std::int64_t inventory_limit{10'000};
};

struct TwoSidedQuote {
    PriceMicros bid{};
    PriceMicros ask{};
    std::int64_t inventory{};
};

class ComputeMarketMaker {
public:
    explicit ComputeMarketMaker(MarketMakerConfig config = {});

    [[nodiscard]] auto quote(PriceMicros reference_price) const -> TwoSidedQuote;
    [[nodiscard]] auto record_fill(MakerFillSide side, Quantity quantity) -> bool;
    [[nodiscard]] auto inventory() const noexcept -> std::int64_t;

private:
    MarketMakerConfig config_;
    std::int64_t inventory_{};
};

}  // namespace cme
