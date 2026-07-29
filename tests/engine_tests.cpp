#include "cme/csv.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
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

auto provider(cme::ProviderId id, cme::Quantity quantity, cme::PriceMicros price,
              std::string region = "us-east") -> cme::Provider {
    return {id, "H100", std::move(region), quantity, price};
}

auto job(cme::JobId id, cme::Quantity quantity, cme::PriceMicros max_price,
         bool split = true) -> cme::Job {
    return {id, "H100", "us-east", quantity, max_price, std::chrono::hours(1), split};
}

void provider_lifecycle() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(1, 32, 2'750'000)));
    CHECK(!engine.add_provider(provider(1, 32, 2'750'000)));
    CHECK(engine.provider_state(1)->provider.quantity == 32);
    CHECK(engine.update_provider(provider(1, 64, 2'500'000)));
    CHECK(engine.provider_state(1)->provider.price_per_gpu_hour == 2'500'000);
    CHECK(engine.remove_provider(1));
    CHECK(!engine.provider_state(1).has_value());
}

void cheapest_single_provider() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(1, 32, 2'750'000)));
    CHECK(engine.add_provider(provider(2, 64, 2'600'000)));
    const auto result = engine.submit_job(job(10, 16, 3'000'000), cme::TimePoint{});
    CHECK(result.accepted());
    CHECK(result.allocations.size() == 1);
    CHECK(result.allocations[0].provider_id == 2);
    CHECK(result.allocations[0].quantity == 16);
    CHECK(result.total_cost_micros == 41'600'000);
}

void deterministic_split_and_tie_break() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(9, 20, 2'500'000)));
    CHECK(engine.add_provider(provider(4, 20, 2'500'000)));
    CHECK(engine.add_provider(provider(7, 20, 2'700'000)));
    const auto result = engine.submit_job(job(10, 48, 3'000'000), cme::TimePoint{});
    CHECK(result.accepted());
    CHECK(result.allocations.size() == 3);
    CHECK(result.allocations[0].provider_id == 4);
    CHECK(result.allocations[1].provider_id == 9);
    CHECK(result.allocations[2].provider_id == 7);
    CHECK(result.allocations[2].quantity == 8);
}

void rejection_modes() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(1, 8, 3'500'000)));
    CHECK(engine.submit_job(job(1, 4, 3'000'000), cme::TimePoint{}).status ==
          cme::MatchStatus::price_exceeded);
    CHECK(engine.submit_job(job(2, 16, 4'000'000), cme::TimePoint{}).status ==
          cme::MatchStatus::insufficient_capacity);
    CHECK(engine.submit_job(job(3, 4, 4'000'000, false), cme::TimePoint{}).accepted());
    CHECK(engine.submit_job(job(3, 1, 4'000'000), cme::TimePoint{}).status ==
          cme::MatchStatus::duplicate_job);
}

void cancellation_and_expiration() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(1, 32, 2'500'000)));
    const auto now = cme::TimePoint{};
    CHECK(engine.submit_job(job(1, 12, 3'000'000), now).accepted());
    CHECK(engine.provider_state(1)->provider.quantity == 20);
    CHECK(!engine.remove_provider(1));
    CHECK(engine.cancel_job(1, now));
    CHECK(engine.provider_state(1)->provider.quantity == 32);

    auto short_job = job(2, 10, 3'000'000);
    short_job.duration = std::chrono::milliseconds(10);
    CHECK(engine.submit_job(short_job, now).accepted());
    CHECK(engine.expire_reservations(now + std::chrono::milliseconds(9)) == 0);
    CHECK(engine.expire_reservations(now + std::chrono::milliseconds(10)) == 1);
    CHECK(engine.provider_state(1)->provider.quantity == 32);
}

void update_safety() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(1, 32, 2'500'000)));
    CHECK(engine.submit_job(job(1, 8, 3'000'000), cme::TimePoint{}).accepted());
    CHECK(engine.update_provider(provider(1, 40, 2'400'000)));
    CHECK(!engine.update_provider(provider(1, 40, 2'400'000, "us-west")));
    CHECK(engine.cancel_job(1, cme::TimePoint{}));
    CHECK(engine.provider_state(1)->provider.quantity == 48);

    cme::MatchingEngine overflow_engine;
    CHECK(overflow_engine.add_provider(
        provider(1, std::numeric_limits<cme::Quantity>::max(), 2'500'000)));
    CHECK(overflow_engine.submit_job(job(1, 1, 3'000'000), cme::TimePoint{}).accepted());
    CHECK(!overflow_engine.update_provider(
        provider(1, std::numeric_limits<cme::Quantity>::max(), 2'500'000)));
}

void invalid_inputs_and_cost_overflow() {
    cme::MatchingEngine engine;
    CHECK(!engine.add_provider(provider(0, 32, 2'500'000)));
    CHECK(!engine.add_provider(provider(1, 0, 2'500'000)));
    CHECK(engine.add_provider(
        provider(1, 32, std::numeric_limits<cme::PriceMicros>::max())));
    auto invalid = job(0, 1, 3'000'000);
    CHECK(engine.submit_job(invalid, cme::TimePoint{}).status ==
          cme::MatchStatus::invalid_job);

    auto expensive = job(1, 32, std::numeric_limits<cme::PriceMicros>::max());
    expensive.duration = std::chrono::milliseconds::max();
    const auto before = engine.provider_state(1).value();
    CHECK(engine.submit_job(expensive, cme::TimePoint{}).status ==
          cme::MatchStatus::cost_overflow);
    CHECK(engine.provider_state(1).value() == before);
    CHECK(engine.reservation_count() == 0);
}

void concurrent_submissions_preserve_capacity() {
    cme::MatchingEngine engine;
    CHECK(engine.add_provider(provider(1, 1'000, 2'500'000)));
    std::atomic<std::size_t> accepted{};
    std::vector<std::jthread> threads;
    for (std::uint64_t thread_id = 0; thread_id < 8; ++thread_id) {
        threads.emplace_back([&, thread_id] {
            for (std::uint64_t i = 0; i < 200; ++i) {
                const auto id = 1 + thread_id * 200 + i;
                accepted += engine.submit_job(job(id, 1, 3'000'000),
                                              cme::TimePoint{}).accepted();
            }
        });
    }
    threads.clear();
    CHECK(accepted == 1'000);
    CHECK(engine.provider_state(1)->provider.quantity == 0);
    CHECK(engine.provider_state(1)->reserved == 1'000);
}

void replay_is_deterministic() {
    const std::string workload =
        "ADD,1,H100,us-east,32,2750000\n"
        "ADD,2,H100,us-east,64,2600000\n"
        "SUBMIT,10,H100,us-east,16,3000000,1000,1,first\n"
        "ADVANCE,1000\n"
        "SUBMIT,11,H100,us-east,48,3000000,1000,1,second\n";
    cme::MatchingEngine first;
    cme::MatchingEngine second;
    std::istringstream input_a(workload);
    std::istringstream input_b(workload);
    std::ostringstream output_a;
    std::ostringstream output_b;
    const auto stats_a = cme::replay_csv(input_a, first, &output_a);
    const auto stats_b = cme::replay_csv(input_b, second, &output_b);
    CHECK(stats_a.errors == 0);
    CHECK(stats_b.errors == 0);
    CHECK(output_a.str() == output_b.str());
    CHECK(first.providers() == second.providers());
}

void randomized_capacity_invariants() {
    constexpr std::uint64_t seed = 0xC0FFEE;
    constexpr cme::Quantity initial_per_provider = 200;
    cme::MatchingEngine engine;
    for (cme::ProviderId id = 1; id <= 8; ++id) {
        CHECK(engine.add_provider(provider(id, initial_per_provider,
                                           2'000'000 + id * 10'000)));
    }

    std::mt19937_64 random(seed);
    std::uniform_int_distribution<cme::Quantity> quantity(1, 24);
    std::vector<cme::JobId> active;
    auto now = cme::TimePoint{};

    for (cme::JobId id = 1; id <= 10'000; ++id) {
        if (!active.empty() && random() % 4 == 0) {
            const auto index = static_cast<std::size_t>(random() % active.size());
            CHECK(engine.cancel_job(active[index], now));
            active[index] = active.back();
            active.pop_back();
        } else {
            auto candidate = job(id, quantity(random), 3'000'000, random() % 2 != 0);
            candidate.duration = std::chrono::milliseconds(10 + random() % 100);
            if (engine.submit_job(candidate, now).accepted()) {
                active.push_back(id);
            }
        }
        if (id % 100 == 0) {
            now += std::chrono::milliseconds(1);
            (void)engine.expire_reservations(now);
            active.erase(
                std::remove_if(active.begin(), active.end(), [&](cme::JobId active_id) {
                    return !engine.reservation(active_id).has_value();
                }),
                active.end());
        }

        std::uint64_t total = 0;
        for (const auto& state : engine.providers()) {
            CHECK(state.total_quantity() == initial_per_provider);
            total += state.total_quantity();
        }
        CHECK(total == 8U * initial_per_provider);
    }
}

}  // namespace

int main() {
    provider_lifecycle();
    cheapest_single_provider();
    deterministic_split_and_tie_break();
    rejection_modes();
    cancellation_and_expiration();
    update_safety();
    invalid_inputs_and_cost_overflow();
    concurrent_submissions_preserve_capacity();
    replay_is_deterministic();
    randomized_capacity_invariants();

    if (failures == 0) {
        std::cout << "All CME tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
