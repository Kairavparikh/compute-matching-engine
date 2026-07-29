#include "cme/pricing.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace cme {
namespace {

auto market_name(std::string_view gpu_type, std::string_view region) -> std::string {
    std::string name;
    name.reserve(gpu_type.size() + region.size() + 1);
    name.append(gpu_type);
    name.push_back('/');
    name.append(region);
    return name;
}

auto scale_price(PriceMicros price, std::int64_t basis_points) -> PriceMicros {
    using Wide = unsigned __int128;
    const auto bounded = std::max<std::int64_t>(0, basis_points);
    const auto result = static_cast<Wide>(price) *
                        static_cast<std::uint64_t>(bounded) / 10'000U;
    return result > std::numeric_limits<PriceMicros>::max()
        ? std::numeric_limits<PriceMicros>::max()
        : static_cast<PriceMicros>(result);
}

}  // namespace

DynamicPricingEngine::DynamicPricingEngine(PricingConfig config) : config_(config) {
    if (config_.floor_price == 0 ||
        config_.floor_price > config_.ceiling_price ||
        config_.target_utilization_bps > 10'000 ||
        config_.demand_weight_bps > 10'000 ||
        config_.smoothing_bps > 10'000) {
        throw std::invalid_argument("invalid pricing configuration");
    }
}

auto DynamicPricingEngine::quote(const MarketSignal& signal) -> PriceDecision {
    if (signal.base_price == 0 || signal.total_quantity == 0 ||
        signal.available_quantity > signal.total_quantity) {
        return {};
    }
    const auto used = signal.total_quantity - signal.available_quantity;
    using Wide = unsigned __int128;
    const auto utilization = static_cast<std::uint32_t>(
        std::min<Wide>(
            10'000,
            static_cast<Wide>(used) * 10'000 / signal.total_quantity));
    const auto pressure = static_cast<std::uint32_t>(
        std::min<Wide>(
            20'000,
            static_cast<Wide>(signal.queued_demand) * 10'000 /
                signal.total_quantity));
    const auto utilization_delta =
        static_cast<std::int64_t>(utilization) -
        static_cast<std::int64_t>(config_.target_utilization_bps);
    const auto demand_adjustment =
        static_cast<std::int64_t>(pressure) * config_.demand_weight_bps / 10'000;
    const auto multiplier = 10'000 + utilization_delta + demand_adjustment;
    const auto raw = std::clamp(
        scale_price(signal.base_price, multiplier),
        config_.floor_price,
        config_.ceiling_price);

    std::lock_guard lock(mutex_);
    const auto name = market_name(signal.gpu_type, signal.region);
    const auto previous = previous_prices_.contains(name)
        ? previous_prices_.at(name)
        : signal.base_price;
    const auto smoothed = static_cast<PriceMicros>(
        (static_cast<Wide>(previous) * config_.smoothing_bps +
         static_cast<Wide>(raw) * (10'000U - config_.smoothing_bps)) /
        10'000U);
    const auto price = std::clamp(
        smoothed, config_.floor_price, config_.ceiling_price);
    previous_prices_[name] = price;
    return {price, utilization, pressure};
}

void DynamicPricingEngine::reset() {
    std::lock_guard lock(mutex_);
    previous_prices_.clear();
}

ComputeMarketMaker::ComputeMarketMaker(MarketMakerConfig config) : config_(config) {
    if (config_.spread_bps > 10'000 ||
        config_.max_inventory_skew_bps > 10'000 ||
        config_.inventory_limit <= 0) {
        throw std::invalid_argument("invalid market maker configuration");
    }
}

auto ComputeMarketMaker::quote(PriceMicros reference_price) const -> TwoSidedQuote {
    const auto skew = inventory_ * config_.max_inventory_skew_bps /
                      config_.inventory_limit;
    const auto center = scale_price(reference_price, 10'000 - skew);
    const auto half_spread = config_.spread_bps / 2;
    const auto bid = scale_price(center, 10'000 - half_spread);
    const auto ask = scale_price(center, 10'000 + half_spread);
    return {std::min(bid, ask), std::max(bid, ask), inventory_};
}

auto ComputeMarketMaker::record_fill(
    MakerFillSide side,
    Quantity quantity) -> bool {
    const auto change = static_cast<std::int64_t>(quantity) *
                        (side == MakerFillSide::provider_buys ? 1 : -1);
    if ((change > 0 && inventory_ > config_.inventory_limit - change) ||
        (change < 0 && inventory_ < -config_.inventory_limit - change)) {
        return false;
    }
    inventory_ += change;
    return true;
}

auto ComputeMarketMaker::inventory() const noexcept -> std::int64_t {
    return inventory_;
}

}  // namespace cme
