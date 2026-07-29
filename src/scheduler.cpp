#include "cme/scheduler.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <map>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace cme {
namespace {

using SimulationTime = std::int64_t;
using Wide = unsigned __int128;

struct ProviderRuntime {
    Provider provider;
    Quantity total{};
    Quantity available{};
};

enum class RuntimeStatus {
    not_arrived,
    pending,
    running,
    completed,
    rejected
};

struct JobRuntime {
    ScheduledJob scheduled_job;
    RuntimeStatus status{RuntimeStatus::not_arrived};
    ScheduleDecision decision;
};

enum class EventType {
    completion,
    arrival,
    deadline
};

struct Event {
    SimulationTime time_ms{};
    EventType type{EventType::arrival};
    std::size_t job_index{};
    std::vector<Allocation> allocations;

    auto operator>(const Event& other) const noexcept -> bool {
        if (time_ms != other.time_ms) {
            return time_ms > other.time_ms;
        }
        return static_cast<int>(type) > static_cast<int>(other.type);
    }
};

auto valid_provider(const Provider& provider) -> bool {
    return provider.id != 0 && !provider.gpu_type.empty() &&
           !provider.region.empty() && provider.quantity != 0 &&
           provider.reliability_bps <= 10'000;
}

auto valid_job(const ScheduledJob& scheduled) -> bool {
    const auto& job = scheduled.job;
    return job.id != 0 && !job.gpu_type.empty() && !job.region.empty() &&
           job.quantity != 0 && job.max_price_per_gpu_hour != 0 &&
           job.duration.count() > 0 && scheduled.arrival.count() >= 0 &&
           scheduled.max_wait.count() >= 0 && job.max_providers != 0 &&
           job.minimum_fault_domains != 0 &&
           job.minimum_fault_domains <= job.max_providers &&
           job.minimum_fault_domains <= job.quantity;
}

auto satisfies_constraints(
    const Provider& provider,
    const ScheduledJob& scheduled) -> bool {
    const auto& job = scheduled.job;
    const auto gpu_matches =
        job.gpu_type == "*" ||
        provider.gpu_type == job.gpu_type ||
        std::ranges::find(
            scheduled.acceptable_gpu_types, provider.gpu_type) !=
            scheduled.acceptable_gpu_types.end();
    return gpu_matches &&
           provider.price_per_gpu_hour <= job.max_price_per_gpu_hour &&
           (!job.require_nvlink || provider.supports_nvlink) &&
           (!job.require_infiniband || provider.supports_infiniband) &&
           (job.max_latency_us == 0 ||
            (provider.latency_us != 0 &&
             provider.latency_us <= job.max_latency_us)) &&
           (job.minimum_fault_domains <= 1 ||
            !provider.fault_domain.empty());
}

auto utilization_bps(const ProviderRuntime& provider) -> std::uint32_t {
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(provider.total - provider.available) *
         10'000U) / provider.total);
}

auto candidate_less(
    const ProviderRuntime& left,
    const ProviderRuntime& right,
    const ScheduledJob& scheduled,
    SchedulingPolicy policy) -> bool {
    const bool left_preferred = left.provider.region == scheduled.job.region;
    const bool right_preferred = right.provider.region == scheduled.job.region;
    if (left_preferred != right_preferred) {
        return left_preferred;
    }

    switch (policy) {
        case SchedulingPolicy::greedy_cheapest:
            if (left.provider.price_per_gpu_hour !=
                right.provider.price_per_gpu_hour) {
                return left.provider.price_per_gpu_hour <
                       right.provider.price_per_gpu_hour;
            }
            break;
        case SchedulingPolicy::lowest_latency:
            if (left.provider.latency_us != right.provider.latency_us) {
                const auto left_latency = left.provider.latency_us == 0
                    ? std::numeric_limits<std::uint32_t>::max()
                    : left.provider.latency_us;
                const auto right_latency = right.provider.latency_us == 0
                    ? std::numeric_limits<std::uint32_t>::max()
                    : right.provider.latency_us;
                return left_latency < right_latency;
            }
            break;
        case SchedulingPolicy::highest_reliability:
            if (left.provider.reliability_bps !=
                right.provider.reliability_bps) {
                return left.provider.reliability_bps >
                       right.provider.reliability_bps;
            }
            break;
        case SchedulingPolicy::best_fit: {
            const bool left_fits = left.available >= scheduled.job.quantity;
            const bool right_fits = right.available >= scheduled.job.quantity;
            if (left_fits != right_fits) {
                return left_fits;
            }
            if (left_fits && left.available != right.available) {
                return left.available < right.available;
            }
            if (!left_fits && left.available != right.available) {
                return left.available > right.available;
            }
            break;
        }
        case SchedulingPolicy::balanced_utilization: {
            const auto left_utilization = utilization_bps(left);
            const auto right_utilization = utilization_bps(right);
            if (left_utilization != right_utilization) {
                return left_utilization < right_utilization;
            }
            break;
        }
    }
    if (left.provider.price_per_gpu_hour != right.provider.price_per_gpu_hour) {
        return left.provider.price_per_gpu_hour <
               right.provider.price_per_gpu_hour;
    }
    return left.provider.id < right.provider.id;
}

auto make_plan(
    std::vector<ProviderRuntime>& providers,
    const ScheduledJob& scheduled,
    SchedulingPolicy policy) -> std::vector<Allocation> {
    std::vector<std::size_t> candidates;
    for (std::size_t index = 0; index < providers.size(); ++index) {
        const auto& provider = providers[index];
        if (provider.available == 0 ||
            !satisfies_constraints(provider.provider, scheduled) ||
            (!scheduled.allow_region_fallback &&
             provider.provider.region != scheduled.job.region)) {
            continue;
        }
        candidates.push_back(index);
    }
    std::ranges::sort(candidates, [&](std::size_t left, std::size_t right) {
        return candidate_less(
            providers[left], providers[right], scheduled, policy);
    });

    const auto& job = scheduled.job;
    if (job.allocation_policy != AllocationPolicy::cheapest_first &&
        job.minimum_fault_domains == 1) {
        for (const auto index : candidates) {
            const auto& provider = providers[index];
            if (provider.available >= job.quantity) {
                return {{
                    provider.provider.id,
                    job.quantity,
                    provider.provider.price_per_gpu_hour,
                }};
            }
        }
    }
    if (!job.allow_split) {
        return {};
    }

    std::vector<Allocation> plan;
    std::unordered_map<ProviderId, Quantity> planned;
    Quantity remaining = job.quantity;
    if (job.minimum_fault_domains > 1) {
        std::unordered_set<std::string> domains;
        for (const auto index : candidates) {
            const auto& provider = providers[index];
            if (domains.insert(provider.provider.fault_domain).second) {
                plan.push_back({
                    provider.provider.id,
                    1,
                    provider.provider.price_per_gpu_hour,
                });
                planned.emplace(provider.provider.id, 1);
                --remaining;
                if (domains.size() == job.minimum_fault_domains) {
                    break;
                }
            }
        }
        if (domains.size() != job.minimum_fault_domains) {
            return {};
        }
    }

    for (const auto index : candidates) {
        const auto& provider = providers[index];
        const auto already = planned.contains(provider.provider.id)
            ? planned.at(provider.provider.id)
            : 0;
        const auto capacity = provider.available - already;
        const auto quantity = std::min(remaining, capacity);
        if (quantity == 0) {
            continue;
        }
        if (planned.contains(provider.provider.id)) {
            const auto allocation = std::ranges::find(
                plan, provider.provider.id, &Allocation::provider_id);
            allocation->quantity += quantity;
            planned[provider.provider.id] += quantity;
        } else {
            if (plan.size() == job.max_providers) {
                continue;
            }
            plan.push_back({
                provider.provider.id,
                quantity,
                provider.provider.price_per_gpu_hour,
            });
            planned.emplace(provider.provider.id, quantity);
        }
        remaining -= quantity;
        if (remaining == 0) {
            return plan;
        }
    }
    return {};
}

auto calculate_cost(
    const std::vector<Allocation>& allocations,
    std::chrono::milliseconds duration) -> std::uint64_t {
    Wide hourly = 0;
    for (const auto& allocation : allocations) {
        hourly += static_cast<Wide>(allocation.price_per_gpu_hour) *
                  allocation.quantity;
    }
    const auto cost = hourly * static_cast<std::uint64_t>(duration.count()) /
                      3'600'000U;
    return cost > std::numeric_limits<std::uint64_t>::max()
        ? std::numeric_limits<std::uint64_t>::max()
        : static_cast<std::uint64_t>(cost);
}

auto allocation_reliability(
    const std::vector<Allocation>& allocations,
    const std::vector<ProviderRuntime>& providers) -> std::uint32_t {
    std::uint64_t weighted = 0;
    std::uint64_t quantity = 0;
    for (const auto& allocation : allocations) {
        const auto provider = std::ranges::find(
            providers, allocation.provider_id,
            [](const ProviderRuntime& value) { return value.provider.id; });
        weighted += static_cast<std::uint64_t>(
                        provider->provider.reliability_bps) *
                    allocation.quantity;
        quantity += allocation.quantity;
    }
    return quantity == 0 ? 0 : static_cast<std::uint32_t>(weighted / quantity);
}

auto external_fragmentation(
    const std::vector<ProviderRuntime>& providers)
    -> std::pair<std::uint64_t, std::uint64_t> {
    struct MarketCapacity {
        std::uint64_t available{};
        std::uint64_t largest{};
    };
    std::map<std::pair<std::string, std::string>, MarketCapacity> markets;
    for (const auto& provider : providers) {
        auto& market = markets[{
            provider.provider.gpu_type,
            provider.provider.region,
        }];
        market.available += provider.available;
        market.largest = std::max<std::uint64_t>(
            market.largest, provider.available);
    }
    std::uint64_t fragmented = 0;
    std::uint64_t available = 0;
    for (const auto& [key, capacity] : markets) {
        (void)key;
        fragmented += capacity.available - capacity.largest;
        available += capacity.available;
    }
    return {fragmented, available};
}

}  // namespace

auto to_string(SchedulingPolicy policy) -> std::string_view {
    switch (policy) {
        case SchedulingPolicy::greedy_cheapest: return "greedy_cheapest";
        case SchedulingPolicy::lowest_latency: return "lowest_latency";
        case SchedulingPolicy::highest_reliability: return "highest_reliability";
        case SchedulingPolicy::best_fit: return "best_fit";
        case SchedulingPolicy::balanced_utilization: return "balanced_utilization";
    }
    return "unknown";
}

ConstraintScheduler::ConstraintScheduler(
    std::vector<Provider> providers,
    SchedulingPolicy policy)
    : providers_(std::move(providers)), policy_(policy) {
    std::unordered_set<ProviderId> ids;
    for (const auto& provider : providers_) {
        if (!valid_provider(provider) || !ids.insert(provider.id).second) {
            throw std::invalid_argument("invalid or duplicate provider");
        }
    }
}

auto ConstraintScheduler::run(std::vector<ScheduledJob> workload) const
    -> SchedulerExperimentResult {
    const auto wall_start = Clock::now();
    std::unordered_set<JobId> job_ids;
    for (const auto& scheduled : workload) {
        if (!valid_job(scheduled) ||
            !job_ids.insert(scheduled.job.id).second) {
            throw std::invalid_argument("invalid or duplicate scheduled job");
        }
    }

    std::vector<ProviderRuntime> providers;
    providers.reserve(providers_.size());
    for (const auto& provider : providers_) {
        providers.push_back({provider, provider.quantity, provider.quantity});
    }
    std::vector<JobRuntime> jobs;
    jobs.reserve(workload.size());
    std::priority_queue<Event, std::vector<Event>, std::greater<>> events;
    for (std::size_t index = 0; index < workload.size(); ++index) {
        const auto arrival = workload[index].arrival.count();
        const auto deadline = arrival + workload[index].max_wait.count();
        jobs.push_back({
            std::move(workload[index]),
            RuntimeStatus::not_arrived,
            {},
        });
        events.push({arrival, EventType::arrival, index, {}});
        events.push({deadline, EventType::deadline, index, {}});
    }

    SchedulerMetrics metrics{.jobs = jobs.size()};
    std::vector<std::size_t> pending;
    SimulationTime previous_time = events.empty() ? 0 : events.top().time_ms;
    Wide used_gpu_ms = 0;
    Wide capacity_gpu_ms = 0;
    Wide fragmented_gpu_ms = 0;
    Wide available_gpu_ms = 0;
    std::uint64_t scheduling_attempts = 0;
    std::uint64_t scheduling_latency_ns = 0;
    std::uint64_t total_wait_ms = 0;
    std::uint64_t total_provider_count = 0;
    std::uint64_t provider_latency_quantity_us = 0;
    std::uint64_t total_allocated_quantity = 0;
    Wide reliability_gpu_ms = 0;
    Wide scheduled_gpu_ms = 0;

    while (!events.empty()) {
        const auto now = events.top().time_ms;
        const auto elapsed = static_cast<std::uint64_t>(now - previous_time);
        std::uint64_t total_capacity = 0;
        std::uint64_t total_used = 0;
        for (const auto& provider : providers) {
            total_capacity += provider.total;
            total_used += provider.total - provider.available;
        }
        const auto [fragmented, available] = external_fragmentation(providers);
        used_gpu_ms += static_cast<Wide>(total_used) * elapsed;
        capacity_gpu_ms += static_cast<Wide>(total_capacity) * elapsed;
        fragmented_gpu_ms += static_cast<Wide>(fragmented) * elapsed;
        available_gpu_ms += static_cast<Wide>(available) * elapsed;
        previous_time = now;

        std::vector<Event> current_events;
        while (!events.empty() && events.top().time_ms == now) {
            current_events.push_back(events.top());
            events.pop();
        }
        for (const auto& event : current_events) {
            if (event.type != EventType::completion) {
                continue;
            }
            for (const auto& allocation : event.allocations) {
                const auto provider = std::ranges::find(
                    providers, allocation.provider_id,
                    [](const ProviderRuntime& value) {
                        return value.provider.id;
                    });
                provider->available += allocation.quantity;
            }
            jobs[event.job_index].status = RuntimeStatus::completed;
        }
        for (const auto& event : current_events) {
            if (event.type != EventType::arrival) {
                continue;
            }
            jobs[event.job_index].status = RuntimeStatus::pending;
            pending.push_back(event.job_index);
        }

        std::ranges::sort(pending, [&](std::size_t left, std::size_t right) {
            const auto& left_job = jobs[left].scheduled_job;
            const auto& right_job = jobs[right].scheduled_job;
            if (left_job.job.priority != right_job.job.priority) {
                return left_job.job.priority > right_job.job.priority;
            }
            if (left_job.arrival != right_job.arrival) {
                return left_job.arrival < right_job.arrival;
            }
            return left_job.job.id < right_job.job.id;
        });
        for (const auto index : pending) {
            auto& runtime = jobs[index];
            if (runtime.status != RuntimeStatus::pending) {
                continue;
            }
            const auto schedule_start = Clock::now();
            auto plan = make_plan(
                providers, runtime.scheduled_job, policy_);
            scheduling_latency_ns += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Clock::now() - schedule_start).count());
            ++scheduling_attempts;
            if (plan.empty()) {
                continue;
            }
            for (const auto& allocation : plan) {
                const auto provider = std::ranges::find(
                    providers, allocation.provider_id,
                    [](const ProviderRuntime& value) {
                        return value.provider.id;
                    });
                provider->available -= allocation.quantity;
            }
            runtime.status = RuntimeStatus::running;
            const auto completion =
                now + runtime.scheduled_job.job.duration.count();
            runtime.decision = {
                .job_id = runtime.scheduled_job.job.id,
                .status = ScheduleDecisionStatus::scheduled,
                .arrival = runtime.scheduled_job.arrival,
                .started_at = std::chrono::milliseconds(now),
                .completed_at = std::chrono::milliseconds(completion),
                .allocations = plan,
                .total_cost_micros = calculate_cost(
                    plan, runtime.scheduled_job.job.duration),
                .reliability_bps = allocation_reliability(plan, providers),
            };
            events.push({
                completion,
                EventType::completion,
                index,
                std::move(plan),
            });
            ++metrics.scheduled;
            metrics.queued += now > runtime.scheduled_job.arrival.count() ? 1U : 0U;
            total_wait_ms += static_cast<std::uint64_t>(
                now - runtime.scheduled_job.arrival.count());
            total_provider_count += runtime.decision.allocations.size();
            for (const auto& allocation : runtime.decision.allocations) {
                const auto provider = std::ranges::find(
                    providers, allocation.provider_id,
                    [](const ProviderRuntime& value) {
                        return value.provider.id;
                    });
                provider_latency_quantity_us +=
                    static_cast<std::uint64_t>(provider->provider.latency_us) *
                    allocation.quantity;
                total_allocated_quantity += allocation.quantity;
            }
            metrics.total_cost_micros += runtime.decision.total_cost_micros;
            const auto gpu_ms = static_cast<Wide>(
                runtime.scheduled_job.job.quantity) *
                static_cast<std::uint64_t>(
                    runtime.scheduled_job.job.duration.count());
            scheduled_gpu_ms += gpu_ms;
            reliability_gpu_ms +=
                gpu_ms * runtime.decision.reliability_bps;
        }

        for (const auto& event : current_events) {
            if (event.type != EventType::deadline) {
                continue;
            }
            auto& runtime = jobs[event.job_index];
            if (runtime.status == RuntimeStatus::pending) {
                runtime.status = RuntimeStatus::rejected;
                runtime.decision = {
                    .job_id = runtime.scheduled_job.job.id,
                    .status = ScheduleDecisionStatus::rejected,
                    .arrival = runtime.scheduled_job.arrival,
                };
                ++metrics.rejected;
            }
        }
        std::erase_if(pending, [&](std::size_t index) {
            return jobs[index].status != RuntimeStatus::pending;
        });
    }

    metrics.acceptance_bps = metrics.jobs == 0 ? 0 :
        static_cast<std::uint32_t>(metrics.scheduled * 10'000U / metrics.jobs);
    metrics.utilization_bps = capacity_gpu_ms == 0 ? 0 :
        static_cast<std::uint32_t>(used_gpu_ms * 10'000U / capacity_gpu_ms);
    metrics.fragmentation_bps = available_gpu_ms == 0 ? 0 :
        static_cast<std::uint32_t>(
            fragmented_gpu_ms * 10'000U / available_gpu_ms);
    metrics.reliability_bps = scheduled_gpu_ms == 0 ? 0 :
        static_cast<std::uint32_t>(
            reliability_gpu_ms / scheduled_gpu_ms);
    metrics.average_wait_us = metrics.scheduled == 0 ? 0 :
        total_wait_ms * 1'000U / metrics.scheduled;
    metrics.average_scheduling_latency_ns = scheduling_attempts == 0 ? 0 :
        scheduling_latency_ns / scheduling_attempts;
    metrics.average_provider_latency_us = total_allocated_quantity == 0 ? 0 :
        static_cast<std::uint32_t>(
            provider_latency_quantity_us / total_allocated_quantity);
    metrics.average_provider_count_x100 = metrics.scheduled == 0 ? 0 :
        static_cast<std::uint32_t>(
            total_provider_count * 100U / metrics.scheduled);
    const auto wall_seconds = std::chrono::duration<double>(
        Clock::now() - wall_start).count();
    metrics.throughput_jobs_per_second =
        wall_seconds == 0.0 ? 0.0 :
        static_cast<double>(metrics.jobs) / wall_seconds;

    SchedulerExperimentResult result{.policy = policy_, .metrics = metrics};
    result.decisions.reserve(jobs.size());
    for (auto& runtime : jobs) {
        result.decisions.push_back(std::move(runtime.decision));
    }
    std::ranges::sort(result.decisions, {}, &ScheduleDecision::job_id);
    return result;
}

auto replay_all_policies(
    const std::vector<Provider>& providers,
    const std::vector<ScheduledJob>& workload)
    -> std::vector<SchedulerExperimentResult> {
    constexpr SchedulingPolicy policies[] = {
        SchedulingPolicy::greedy_cheapest,
        SchedulingPolicy::lowest_latency,
        SchedulingPolicy::highest_reliability,
        SchedulingPolicy::best_fit,
        SchedulingPolicy::balanced_utilization,
    };
    std::vector<SchedulerExperimentResult> results;
    results.reserve(std::size(policies));
    for (const auto policy : policies) {
        results.push_back(ConstraintScheduler(providers, policy).run(workload));
    }
    return results;
}

}  // namespace cme
