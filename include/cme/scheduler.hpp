#pragma once

#include "cme/types.hpp"

#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

namespace cme {

enum class SchedulingPolicy {
    greedy_cheapest,
    lowest_latency,
    highest_reliability,
    best_fit,
    balanced_utilization
};

[[nodiscard]] auto to_string(SchedulingPolicy policy) -> std::string_view;

struct ScheduledJob {
    Job job;
    std::chrono::milliseconds arrival{};
    std::chrono::milliseconds max_wait{};
    bool allow_region_fallback{};
    std::vector<std::string> acceptable_gpu_types;
};

enum class ScheduleDecisionStatus {
    scheduled,
    rejected
};

struct ScheduleDecision {
    JobId job_id{};
    ScheduleDecisionStatus status{ScheduleDecisionStatus::rejected};
    std::chrono::milliseconds arrival{};
    std::chrono::milliseconds started_at{};
    std::chrono::milliseconds completed_at{};
    std::vector<Allocation> allocations;
    std::uint64_t total_cost_micros{};
    std::uint32_t reliability_bps{};
};

struct SchedulerMetrics {
    std::uint64_t jobs{};
    std::uint64_t scheduled{};
    std::uint64_t rejected{};
    std::uint64_t queued{};
    std::uint32_t acceptance_bps{};
    std::uint32_t utilization_bps{};
    std::uint32_t fragmentation_bps{};
    std::uint32_t reliability_bps{};
    std::uint64_t average_wait_us{};
    std::uint64_t average_scheduling_latency_ns{};
    std::uint32_t average_provider_latency_us{};
    std::uint32_t average_provider_count_x100{};
    std::uint64_t total_cost_micros{};
    double throughput_jobs_per_second{};
};

struct SchedulerExperimentResult {
    SchedulingPolicy policy{SchedulingPolicy::greedy_cheapest};
    SchedulerMetrics metrics;
    std::vector<ScheduleDecision> decisions;
};

class ConstraintScheduler {
public:
    ConstraintScheduler(
        std::vector<Provider> providers,
        SchedulingPolicy policy);

    [[nodiscard]] auto run(std::vector<ScheduledJob> workload) const
        -> SchedulerExperimentResult;

private:
    std::vector<Provider> providers_;
    SchedulingPolicy policy_;
};

[[nodiscard]] auto replay_all_policies(
    const std::vector<Provider>& providers,
    const std::vector<ScheduledJob>& workload)
    -> std::vector<SchedulerExperimentResult>;

}  // namespace cme
