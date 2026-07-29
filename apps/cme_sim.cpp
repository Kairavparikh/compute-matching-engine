#include "cme/auction.hpp"
#include "cme/concurrent_engine.hpp"
#include "cme/distributed.hpp"
#include "cme/prediction_market.hpp"
#include "cme/pricing.hpp"

#include <chrono>
#include <iostream>

int main() {
    const auto now = cme::TimePoint{};
    cme::SchedulerCluster cluster;
    (void)cluster.add_node({1, "scheduler-a:9000", 1, now, true});
    (void)cluster.add_node({2, "scheduler-b:9000", 1, now, true});
    (void)cluster.add_node({3, "scheduler-c:9000", 1, now, true});
    const auto assignment = cluster.assign("H100", "us-east", 2);

    cme::DynamicPricingEngine pricing;
    const auto price = pricing.quote({
        "H100", "us-east", 2'500'000, 32, 128, 40,
    });

    cme::UniformPriceAuction auction;
    const auto auction_result = auction.clear(
        {{100, 24, 3'000'000}, {101, 16, 2'800'000}},
        {{1, 20, 2'300'000}, {2, 32, 2'600'000}});

    cme::ShardedMatchingEngine engine(8);
    (void)engine.add_provider({1, "H100", "us-east", 20, 2'300'000});
    (void)engine.add_provider({2, "H100", "us-east", 32, 2'600'000});
    const auto match = engine.submit_job({
        .id = 100,
        .gpu_type = "H100",
        .region = "us-east",
        .quantity = 24,
        .max_price_per_gpu_hour = 3'000'000,
        .duration = std::chrono::hours(1),
        .allow_split = true,
        .allocation_policy = cme::AllocationPolicy::cheapest_first,
        .max_providers = 2,
    }, now);

    cme::ComputePredictionMarket prediction;
    (void)prediction.deposit("demand-bull", 10'000'000);
    (void)prediction.deposit("demand-bear", 10'000'000);
    (void)prediction.create_market({
        1, "H100", "us-east", 10'000, now + std::chrono::hours(1),
    });
    (void)prediction.place_order(
        1, "demand-bull", cme::PredictionOutcome::yes, 600'000, 10, now);
    const auto prediction_trade = prediction.place_order(
        1, "demand-bear", cme::PredictionOutcome::no, 450'000, 10, now);

    std::cout
        << "{\n"
        << "  \"scheduler_primary\": " << assignment->primary << ",\n"
        << "  \"dynamic_price_micros\": " << price.price << ",\n"
        << "  \"auction_clearing_price_micros\": "
        << auction_result.clearing_price << ",\n"
        << "  \"auction_matched_gpus\": "
        << auction_result.matched_quantity << ",\n"
        << "  \"job_accepted\": " << (match.accepted() ? "true" : "false") << ",\n"
        << "  \"job_provider_count\": " << match.allocations.size() << ",\n"
        << "  \"prediction_fills\": " << prediction_trade.fills.size() << "\n"
        << "}\n";
    return match.accepted() && !prediction_trade.fills.empty() ? 0 : 1;
}
