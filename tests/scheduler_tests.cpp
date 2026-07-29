#include "cme/scheduler.hpp"

#include <chrono>
#include <iostream>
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
    std::uint32_t latency,
    std::uint32_t reliability,
    std::string region = "us-east") -> cme::Provider {
    cme::Provider result{
        id, "H100", std::move(region), quantity, price,
    };
    result.latency_us = latency;
    result.reliability_bps = reliability;
    result.fault_domain = "zone-" + std::to_string(id);
    return result;
}

auto scheduled_job(
    cme::JobId id,
    cme::Quantity quantity,
    std::chrono::milliseconds arrival = std::chrono::milliseconds(0),
    std::chrono::milliseconds duration = std::chrono::milliseconds(10),
    std::chrono::milliseconds max_wait = std::chrono::milliseconds(0),
    std::uint32_t priority = 0) -> cme::ScheduledJob {
    cme::Job job{
        .id = id,
        .gpu_type = "H100",
        .region = "us-east",
        .quantity = quantity,
        .max_price_per_gpu_hour = 4'000'000,
        .duration = duration,
        .allow_split = false,
        .priority = priority,
    };
    return {std::move(job), arrival, max_wait, false};
}

void each_policy_selects_its_objective() {
    const std::vector<cme::Provider> providers{
        provider(1, 64, 2'000'000, 100, 9'000),
        provider(2, 64, 2'500'000, 20, 9'500),
        provider(3, 16, 2'600'000, 40, 9'990),
    };
    const std::vector<cme::ScheduledJob> jobs{scheduled_job(1, 16)};

    const auto cheapest = cme::ConstraintScheduler(
        providers, cme::SchedulingPolicy::greedy_cheapest).run(jobs);
    const auto latency = cme::ConstraintScheduler(
        providers, cme::SchedulingPolicy::lowest_latency).run(jobs);
    const auto reliability = cme::ConstraintScheduler(
        providers, cme::SchedulingPolicy::highest_reliability).run(jobs);
    const auto best_fit = cme::ConstraintScheduler(
        providers, cme::SchedulingPolicy::best_fit).run(jobs);

    CHECK(cheapest.decisions[0].allocations[0].provider_id == 1);
    CHECK(latency.decisions[0].allocations[0].provider_id == 2);
    CHECK(reliability.decisions[0].allocations[0].provider_id == 3);
    CHECK(best_fit.decisions[0].allocations[0].provider_id == 3);
    CHECK(latency.metrics.average_provider_latency_us <
          cheapest.metrics.average_provider_latency_us);
}

void balanced_policy_spreads_load() {
    const std::vector<cme::Provider> providers{
        provider(1, 16, 2'000'000, 50, 9'900),
        provider(2, 16, 2'000'000, 50, 9'900),
    };
    const std::vector<cme::ScheduledJob> jobs{
        scheduled_job(1, 8),
        scheduled_job(2, 8),
    };
    const auto result = cme::ConstraintScheduler(
        providers, cme::SchedulingPolicy::balanced_utilization).run(jobs);
    CHECK(result.metrics.scheduled == 2);
    CHECK(result.decisions[0].allocations[0].provider_id !=
          result.decisions[1].allocations[0].provider_id);
}

void priority_queue_and_waiting() {
    const std::vector<cme::Provider> providers{
        provider(1, 1, 2'000'000, 50, 9'900),
    };
    const std::vector<cme::ScheduledJob> jobs{
        scheduled_job(1, 1, std::chrono::milliseconds(0),
                      std::chrono::milliseconds(10)),
        scheduled_job(2, 1, std::chrono::milliseconds(1),
                      std::chrono::milliseconds(10),
                      std::chrono::milliseconds(20), 1),
        scheduled_job(3, 1, std::chrono::milliseconds(2),
                      std::chrono::milliseconds(1),
                      std::chrono::milliseconds(20), 10),
        scheduled_job(4, 1, std::chrono::milliseconds(3),
                      std::chrono::milliseconds(1),
                      std::chrono::milliseconds(0), 100),
    };
    const auto result = cme::ConstraintScheduler(
        providers, cme::SchedulingPolicy::greedy_cheapest).run(jobs);
    CHECK(result.metrics.scheduled == 3);
    CHECK(result.metrics.rejected == 1);
    CHECK(result.metrics.queued == 2);
    CHECK(result.decisions[2].started_at == std::chrono::milliseconds(10));
    CHECK(result.decisions[1].started_at == std::chrono::milliseconds(11));
    CHECK(result.decisions[3].status == cme::ScheduleDecisionStatus::rejected);
}

void split_constraints_and_region_fallback() {
    auto east = provider(1, 8, 2'000'000, 40, 9'900);
    east.supports_nvlink = true;
    east.supports_infiniband = true;
    east.fault_domain = "zone-a";
    auto west = provider(2, 8, 1'900'000, 45, 9'800, "us-west");
    west.supports_nvlink = true;
    west.supports_infiniband = true;
    west.fault_domain = "zone-b";

    auto workload = scheduled_job(1, 12);
    workload.job.allow_split = true;
    workload.job.max_providers = 2;
    workload.job.minimum_fault_domains = 2;
    workload.job.require_nvlink = true;
    workload.job.require_infiniband = true;
    workload.job.max_latency_us = 50;
    workload.allow_region_fallback = true;
    const auto accepted = cme::ConstraintScheduler(
        {east, west}, cme::SchedulingPolicy::greedy_cheapest).run({workload});
    CHECK(accepted.metrics.scheduled == 1);
    CHECK(accepted.decisions[0].allocations.size() == 2);

    workload.allow_region_fallback = false;
    const auto rejected = cme::ConstraintScheduler(
        {east, west}, cme::SchedulingPolicy::greedy_cheapest).run({workload});
    CHECK(rejected.metrics.rejected == 1);
}

void identical_workload_replay_metrics() {
    const std::vector<cme::Provider> providers{
        provider(1, 16, 2'000'000, 100, 9'000),
        provider(2, 16, 2'500'000, 20, 9'990),
    };
    std::vector<cme::ScheduledJob> workload;
    for (std::uint64_t id = 1; id <= 100; ++id) {
        workload.push_back(scheduled_job(
            id, 2,
            std::chrono::milliseconds(static_cast<std::int64_t>(id)),
            std::chrono::milliseconds(20),
            std::chrono::milliseconds(50),
            static_cast<std::uint32_t>(id % 4)));
    }
    const auto results = cme::replay_all_policies(providers, workload);
    CHECK(results.size() == 5);
    for (const auto& result : results) {
        CHECK(result.metrics.jobs == workload.size());
        CHECK(result.metrics.scheduled + result.metrics.rejected ==
              workload.size());
        CHECK(result.decisions.size() == workload.size());
        CHECK(result.metrics.acceptance_bps <= 10'000);
        CHECK(result.metrics.utilization_bps <= 10'000);
        CHECK(result.metrics.reliability_bps <= 10'000);
    }
    CHECK(results[0].metrics.total_cost_micros <
          results[2].metrics.total_cost_micros);
    CHECK(results[2].metrics.reliability_bps >
          results[0].metrics.reliability_bps);
}

}  // namespace

int main() {
    each_policy_selects_its_objective();
    balanced_policy_spreads_load();
    priority_queue_and_waiting();
    split_constraints_and_region_fallback();
    identical_workload_replay_metrics();

    if (failures == 0) {
        std::cout << "All scheduler tests passed\n";
        return 0;
    }
    std::cerr << failures << " scheduler test(s) failed\n";
    return 1;
}
