#include "cme/auction.hpp"
#include "cme/concurrent_engine.hpp"
#include "cme/distributed.hpp"
#include "cme/mpmc_queue.hpp"
#include "cme/prediction_market.hpp"
#include "cme/pricing.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

namespace {

int failures = 0;

#define CHECK(expression)                                                        \
    do {                                                                         \
        if (!(expression)) {                                                     \
            std::cerr << __FILE__ << ':' << __LINE__                             \
                      << " CHECK failed: " #expression "\n";                    \
            ++failures;                                                          \
        }                                                                        \
    } while (false)

auto provider(
    cme::ProviderId id,
    cme::Quantity quantity,
    cme::PriceMicros price,
    std::string gpu = "H100",
    std::string region = "us-east") -> cme::Provider {
    return {id, std::move(gpu), std::move(region), quantity, price};
}

auto job(
    cme::JobId id,
    cme::Quantity quantity,
    std::string gpu = "H100",
    std::string region = "us-east") -> cme::Job {
    return {
        .id = id,
        .gpu_type = std::move(gpu),
        .region = std::move(region),
        .quantity = quantity,
        .max_price_per_gpu_hour = 4'000'000,
        .duration = std::chrono::hours(1),
        .allow_split = true,
    };
}

void allocation_policies_and_limits() {
    cme::MatchingEngine single;
    CHECK(single.add_provider(provider(1, 30, 3'000'000)));
    CHECK(single.add_provider(provider(2, 20, 1'000'000)));
    CHECK(single.add_provider(provider(3, 20, 2'000'000)));
    auto locality_job = job(1, 30);
    const auto locality = single.submit_job(locality_job, cme::TimePoint{});
    CHECK(locality.accepted());
    CHECK(locality.allocations.size() == 1);
    CHECK(locality.allocations.front().provider_id == 1);

    cme::MatchingEngine cheapest;
    CHECK(cheapest.add_provider(provider(1, 30, 3'000'000)));
    CHECK(cheapest.add_provider(provider(2, 20, 1'000'000)));
    CHECK(cheapest.add_provider(provider(3, 20, 2'000'000)));
    auto price_job = job(1, 30);
    price_job.allocation_policy = cme::AllocationPolicy::cheapest_first;
    const auto price_result = cheapest.submit_job(price_job, cme::TimePoint{});
    CHECK(price_result.accepted());
    CHECK(price_result.allocations.size() == 2);
    CHECK(price_result.allocations[0].provider_id == 2);
    CHECK(price_result.allocations[1].provider_id == 3);

    cme::MatchingEngine limited;
    CHECK(limited.add_provider(provider(1, 10, 1'000'000)));
    CHECK(limited.add_provider(provider(2, 10, 1'100'000)));
    auto limited_job = job(1, 20);
    limited_job.max_providers = 1;
    CHECK(limited.submit_job(limited_job, cme::TimePoint{}).status ==
          cme::MatchStatus::insufficient_capacity);

    cme::MatchingEngine topology;
    auto rack_a = provider(1, 16, 2'000'000);
    rack_a.supports_nvlink = true;
    rack_a.supports_infiniband = true;
    rack_a.latency_us = 40;
    rack_a.rack = "rack-a";
    rack_a.fault_domain = "zone-a";
    auto rack_b = provider(2, 16, 2'100'000);
    rack_b.supports_nvlink = true;
    rack_b.supports_infiniband = true;
    rack_b.latency_us = 45;
    rack_b.rack = "rack-b";
    rack_b.fault_domain = "zone-b";
    CHECK(topology.add_provider(rack_a));
    CHECK(topology.add_provider(rack_b));
    auto resilient = job(1, 20);
    resilient.require_nvlink = true;
    resilient.require_infiniband = true;
    resilient.max_latency_us = 50;
    resilient.minimum_fault_domains = 2;
    resilient.max_providers = 2;
    const auto resilient_result =
        topology.submit_job(resilient, cme::TimePoint{});
    CHECK(resilient_result.accepted());
    CHECK(resilient_result.allocations.size() == 2);

    cme::MatchingEngine missing_capability;
    CHECK(missing_capability.add_provider(provider(1, 32, 2'000'000)));
    auto constrained = job(1, 4);
    constrained.require_infiniband = true;
    CHECK(missing_capability.submit_job(constrained, cme::TimePoint{}).status ==
          cme::MatchStatus::constraints_unsatisfied);
}

void sharded_engine_concurrency() {
    cme::ShardedMatchingEngine engine(8);
    CHECK(engine.shard_count() == 8);
    CHECK(engine.add_provider(provider(1, 500, 2'500'000)));
    CHECK(engine.add_provider(provider(2, 500, 2'000'000, "A100", "us-west")));

    std::atomic<std::size_t> accepted{};
    std::vector<std::jthread> threads;
    for (std::uint64_t thread_id = 0; thread_id < 8; ++thread_id) {
        threads.emplace_back([&, thread_id] {
            for (std::uint64_t index = 0; index < 200; ++index) {
                const auto id = thread_id * 200 + index + 1;
                const bool second_market = id % 2 == 0;
                accepted += engine.submit_job(
                    job(id, 1,
                        second_market ? "A100" : "H100",
                        second_market ? "us-west" : "us-east"),
                    cme::TimePoint{}).accepted();
            }
        });
    }
    threads.clear();
    CHECK(accepted == 1'000);
    CHECK(engine.reservation_count() == 1'000);
    CHECK(engine.provider_state(1)->reserved == 500);
    CHECK(engine.provider_state(2)->reserved == 500);
    CHECK(engine.expire_reservations(cme::TimePoint{} + std::chrono::hours(1)) ==
          1'000);
}

void lock_free_queue_mpmc() {
    constexpr std::size_t producers = 4;
    constexpr std::size_t values_per_producer = 5'000;
    constexpr std::size_t total = producers * values_per_producer;
    cme::BoundedMpmcQueue<std::uint64_t> queue(1'024);
    CHECK(queue.capacity() == 1'024);
    std::vector<std::atomic<bool>> seen(total);
    std::atomic<std::size_t> consumed{};
    std::vector<std::jthread> threads;

    for (std::size_t producer = 0; producer < producers; ++producer) {
        threads.emplace_back([&, producer] {
            for (std::size_t index = 0; index < values_per_producer; ++index) {
                const auto value = producer * values_per_producer + index;
                while (!queue.try_push(value)) {
                    std::this_thread::yield();
                }
            }
        });
    }
    for (std::size_t consumer = 0; consumer < producers; ++consumer) {
        threads.emplace_back([&] {
            while (consumed.load(std::memory_order_relaxed) < total) {
                std::uint64_t value{};
                if (queue.try_pop(value)) {
                    CHECK(value < total);
                    CHECK(!seen[value].exchange(true));
                    consumed.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }
    threads.clear();
    CHECK(consumed == total);
    for (const auto& value_seen : seen) {
        CHECK(value_seen.load());
    }
}

void uniform_price_auction() {
    cme::UniformPriceAuction auction;
    const auto result = auction.clear(
        {{1, 4, 3'000'000}, {2, 4, 2'800'000}},
        {{10, 3, 2'000'000}, {11, 5, 2'500'000}});
    CHECK(result.matched_quantity == 8);
    CHECK(result.trades.size() == 3);
    CHECK(result.clearing_price == 2'650'000);
    for (const auto& trade : result.trades) {
        CHECK(trade.clearing_price == result.clearing_price);
    }
}

void dynamic_pricing_and_market_maker() {
    cme::DynamicPricingEngine pricing({
        .floor_price = 1'000'000,
        .ceiling_price = 5'000'000,
        .target_utilization_bps = 5'000,
        .demand_weight_bps = 5'000,
        .smoothing_bps = 0,
    });
    const auto low = pricing.quote({
        "H100", "us-east", 2'000'000, 90, 100, 0,
    });
    const auto high = pricing.quote({
        "H100", "us-east", 2'000'000, 10, 100, 100,
    });
    CHECK(low.price < 2'000'000);
    CHECK(high.price > 2'000'000);
    CHECK(high.utilization_bps == 9'000);
    CHECK(high.demand_pressure_bps == 10'000);

    cme::ComputeMarketMaker maker({
        .spread_bps = 200,
        .max_inventory_skew_bps = 1'000,
        .inventory_limit = 100,
    });
    const auto neutral = maker.quote(2'000'000);
    CHECK(neutral.bid < 2'000'000);
    CHECK(neutral.ask > 2'000'000);
    CHECK(maker.record_fill(cme::MakerFillSide::provider_buys, 50));
    const auto long_quote = maker.quote(2'000'000);
    CHECK(long_quote.bid < neutral.bid);
    CHECK(!maker.record_fill(cme::MakerFillSide::provider_buys, 51));
}

void distributed_assignment_and_failover() {
    cme::SchedulerCluster cluster;
    const auto now = cme::TimePoint{};
    CHECK(cluster.add_node({1, "node-a:9000", 1, now, true}));
    CHECK(cluster.add_node({2, "node-b:9000", 1, now, true}));
    CHECK(cluster.add_node({3, "node-c:9000", 1, now, true}));
    const auto first = cluster.assign("H100", "us-east", 3);
    const auto repeated = cluster.assign("H100", "us-east", 3);
    CHECK(first.has_value());
    CHECK(first == repeated);
    CHECK(first->replicas.size() == 2);

    CHECK(cluster.heartbeat(first->primary, now + std::chrono::milliseconds(5)));
    CHECK(cluster.expire_nodes(
              now + std::chrono::milliseconds(10),
              std::chrono::milliseconds(10)) == 2);
    const auto failover = cluster.assign("H100", "us-east", 3);
    CHECK(failover.has_value());
    CHECK(failover->primary == first->primary);
    CHECK(failover->replicas.empty());
}

void collateralized_prediction_market() {
    cme::ComputePredictionMarket prediction;
    const auto now = cme::TimePoint{};
    CHECK(prediction.deposit("alice", 10'000'000));
    CHECK(prediction.deposit("bob", 10'000'000));
    CHECK(prediction.create_market({
        1, "H100", "us-east", 10'000, now + std::chrono::seconds(10),
    }));

    const auto yes = prediction.place_order(
        1, "alice", cme::PredictionOutcome::yes, 600'000, 10, now);
    CHECK(yes.status == cme::PredictionOrderStatus::accepted);
    CHECK(yes.fills.empty());
    const auto no = prediction.place_order(
        1, "bob", cme::PredictionOutcome::no, 450'000, 10, now);
    CHECK(no.status == cme::PredictionOrderStatus::accepted);
    CHECK(no.fills.size() == 1);
    CHECK(no.fills[0].yes_price == 575'000);
    CHECK(no.fills[0].no_price == 425'000);

    const auto open = prediction.market(1);
    CHECK(open->collateral_micros == 10'000'000);
    CHECK(open->last_yes_price == 575'000);
    CHECK(prediction.settle(
        1, 12'000, now + std::chrono::seconds(10)));
    CHECK(prediction.balance("alice") == 14'250'000);
    CHECK(prediction.balance("bob") == 5'750'000);
    CHECK(prediction.market(1)->settled);
}

}  // namespace

int main() {
    allocation_policies_and_limits();
    sharded_engine_concurrency();
    lock_free_queue_mpmc();
    uniform_price_auction();
    dynamic_pricing_and_market_maker();
    distributed_assignment_and_failover();
    collateralized_prediction_market();

    if (failures == 0) {
        std::cout << "All future-phase tests passed\n";
        return 0;
    }
    std::cerr << failures << " future-phase test(s) failed\n";
    return 1;
}
