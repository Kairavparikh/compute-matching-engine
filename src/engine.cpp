#include "cme/engine.hpp"

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace cme {

auto to_string(MatchStatus status) -> const char* {
    switch (status) {
        case MatchStatus::accepted: return "accepted";
        case MatchStatus::invalid_job: return "invalid_job";
        case MatchStatus::duplicate_job: return "duplicate_job";
        case MatchStatus::insufficient_capacity: return "insufficient_capacity";
        case MatchStatus::price_exceeded: return "price_exceeded";
        case MatchStatus::constraints_unsatisfied: return "constraints_unsatisfied";
        case MatchStatus::cost_overflow: return "cost_overflow";
    }
    return "unknown";
}

auto MatchingEngine::valid_provider(const Provider& provider) -> bool {
    return provider.id != 0 && !provider.gpu_type.empty() && !provider.region.empty() &&
           provider.quantity != 0 && provider.price_per_gpu_hour != 0;
}

auto MatchingEngine::valid_job(const Job& job) -> bool {
    return job.id != 0 && !job.gpu_type.empty() && !job.region.empty() &&
           job.quantity != 0 && job.max_price_per_gpu_hour != 0 &&
           job.duration.count() > 0 && job.max_providers != 0 &&
           job.minimum_fault_domains != 0 &&
           job.minimum_fault_domains <= job.max_providers &&
           job.minimum_fault_domains <= job.quantity;
}

auto MatchingEngine::key_for(const Provider& provider) -> MarketKey {
    return {provider.gpu_type, provider.region};
}

void MatchingEngine::index_provider(const Provider& provider) {
    markets_[key_for(provider)].insert({provider.price_per_gpu_hour, provider.id});
}

void MatchingEngine::unindex_provider(const Provider& provider) {
    const auto market_it = markets_.find(key_for(provider));
    if (market_it == markets_.end()) {
        return;
    }
    market_it->second.erase({provider.price_per_gpu_hour, provider.id});
    if (market_it->second.empty()) {
        markets_.erase(market_it);
    }
}

auto MatchingEngine::add_provider(Provider provider) -> bool {
    if (!valid_provider(provider)) {
        return false;
    }
    std::unique_lock lock(mutex_);
    if (providers_.contains(provider.id)) {
        return false;
    }
    const auto id = provider.id;
    index_provider(provider);
    providers_.emplace(id, ProviderState{std::move(provider), 0});
    return true;
}

auto MatchingEngine::remove_provider(ProviderId id) -> bool {
    std::unique_lock lock(mutex_);
    const auto it = providers_.find(id);
    if (it == providers_.end() || it->second.reserved != 0) {
        return false;
    }
    unindex_provider(it->second.provider);
    providers_.erase(it);
    return true;
}

auto MatchingEngine::update_provider(Provider provider) -> bool {
    if (!valid_provider(provider)) {
        return false;
    }
    std::unique_lock lock(mutex_);
    const auto it = providers_.find(provider.id);
    if (it == providers_.end()) {
        return false;
    }
    const bool identity_changed =
        it->second.provider.gpu_type != provider.gpu_type ||
        it->second.provider.region != provider.region ||
        it->second.provider.supports_nvlink != provider.supports_nvlink ||
        it->second.provider.supports_infiniband != provider.supports_infiniband ||
        it->second.provider.latency_us != provider.latency_us ||
        it->second.provider.rack != provider.rack ||
        it->second.provider.fault_domain != provider.fault_domain;
    if (identity_changed && it->second.reserved != 0) {
        return false;
    }
    if (provider.quantity >
        std::numeric_limits<Quantity>::max() - it->second.reserved) {
        return false;
    }
    unindex_provider(it->second.provider);
    const auto reserved = it->second.reserved;
    it->second = ProviderState{std::move(provider), reserved};
    index_provider(it->second.provider);
    return true;
}

auto MatchingEngine::submit_job(const Job& job, TimePoint now) -> MatchResult {
    if (!valid_job(job)) {
        return {.status = MatchStatus::invalid_job};
    }

    std::unique_lock lock(mutex_);
    (void)expire_locked(now);
    if (seen_jobs_.contains(job.id)) {
        return {.status = MatchStatus::duplicate_job};
    }
    seen_jobs_.insert(job.id);

    const MarketKey key{job.gpu_type, job.region};
    const auto market_it = markets_.find(key);
    if (market_it == markets_.end()) {
        return {.status = MatchStatus::insufficient_capacity};
    }

    std::vector<Allocation> plan;
    Quantity remaining = job.quantity;
    bool any_inventory = false;
    bool affordable_inventory = false;
    bool constraint_inventory = false;

    const auto satisfies_constraints = [&](const Provider& provider) {
        return (!job.require_nvlink || provider.supports_nvlink) &&
               (!job.require_infiniband || provider.supports_infiniband) &&
               (job.max_latency_us == 0 ||
                (provider.latency_us != 0 &&
                 provider.latency_us <= job.max_latency_us)) &&
               (job.minimum_fault_domains <= 1 ||
                !provider.fault_domain.empty());
    };

    std::vector<Quote> candidates;
    candidates.reserve(market_it->second.size());
    for (const auto& quote : market_it->second) {
        const auto& provider = providers_.at(quote.id).provider;
        any_inventory |= provider.quantity != 0;
        if (provider.quantity == 0 || quote.price > job.max_price_per_gpu_hour) {
            continue;
        }
        affordable_inventory = true;
        if (satisfies_constraints(provider)) {
            constraint_inventory = true;
            candidates.push_back(quote);
        }
    }

    if (job.allocation_policy != AllocationPolicy::cheapest_first &&
        job.minimum_fault_domains == 1) {
        // Prefer a single provider, preserving locality and minimizing fragmentation.
        for (const auto& quote : candidates) {
            const auto& state = providers_.at(quote.id);
            if (state.provider.quantity >= job.quantity) {
                plan.push_back({quote.id, job.quantity, quote.price});
                remaining = 0;
                break;
            }
        }
    }

    if (remaining != 0 && job.allow_split) {
        plan.clear();
        remaining = job.quantity;
        if (job.allocation_policy == AllocationPolicy::fewest_providers) {
            std::ranges::sort(candidates, [&](const Quote& left, const Quote& right) {
                const auto left_quantity = providers_.at(left.id).provider.quantity;
                const auto right_quantity = providers_.at(right.id).provider.quantity;
                if (left_quantity != right_quantity) {
                    return left_quantity > right_quantity;
                }
                return left < right;
            });
        }

        std::unordered_map<ProviderId, Quantity> planned;
        if (job.minimum_fault_domains > 1) {
            std::unordered_set<std::string> domains;
            for (const auto& quote : candidates) {
                const auto& provider = providers_.at(quote.id).provider;
                if (domains.insert(provider.fault_domain).second) {
                    plan.push_back({quote.id, 1, quote.price});
                    planned.emplace(quote.id, 1);
                    --remaining;
                    if (domains.size() == job.minimum_fault_domains) {
                        break;
                    }
                }
            }
            if (domains.size() != job.minimum_fault_domains) {
                return {.status = MatchStatus::constraints_unsatisfied};
            }
        }

        for (const auto& quote : candidates) {
            const auto& state = providers_.at(quote.id);
            const auto already_planned = planned.contains(quote.id)
                ? planned.at(quote.id)
                : 0;
            const auto capacity = state.provider.quantity - already_planned;
            const auto allocated = std::min(remaining, capacity);
            if (allocated != 0) {
                if (planned.contains(quote.id)) {
                    const auto allocation_it = std::ranges::find(
                        plan, quote.id, &Allocation::provider_id);
                    allocation_it->quantity += allocated;
                    planned[quote.id] += allocated;
                } else if (plan.size() < job.max_providers) {
                    plan.push_back({quote.id, allocated, quote.price});
                    planned.emplace(quote.id, allocated);
                } else {
                    break;
                }
                remaining -= allocated;
            }
            if (remaining == 0) {
                break;
            }
        }
    }

    if (remaining != 0) {
        if (!any_inventory || constraint_inventory) {
            return {.status = MatchStatus::insufficient_capacity};
        }
        return {.status = affordable_inventory
            ? MatchStatus::constraints_unsatisfied
            : MatchStatus::price_exceeded};
    }

    using WideCost = unsigned __int128;
    WideCost hourly_cost = 0;
    for (const auto& allocation : plan) {
        hourly_cost += static_cast<WideCost>(allocation.price_per_gpu_hour) *
                       allocation.quantity;
    }

    const auto duration_ms = static_cast<std::uint64_t>(job.duration.count());
    const auto wide_total_cost = (hourly_cost * duration_ms) / 3'600'000U;
    if (wide_total_cost > std::numeric_limits<std::uint64_t>::max()) {
        return {.status = MatchStatus::cost_overflow};
    }
    const auto total_cost = static_cast<std::uint64_t>(wide_total_cost);

    for (const auto& allocation : plan) {
        auto& state = providers_.at(allocation.provider_id);
        state.provider.quantity -= allocation.quantity;
        state.reserved += allocation.quantity;
    }
    const auto expiry = now + job.duration;
    Reservation reservation{job.id, plan, expiry, total_cost};
    reservations_.emplace(job.id, reservation);
    expirations_.push({expiry, job.id});

    return {
        .status = MatchStatus::accepted,
        .allocations = std::move(plan),
        .total_cost_micros = total_cost,
        .expires_at = expiry,
    };
}

void MatchingEngine::release_reservation(const Reservation& reservation) {
    for (const auto& allocation : reservation.allocations) {
        const auto provider_it = providers_.find(allocation.provider_id);
        if (provider_it == providers_.end()) {
            continue;
        }
        auto& state = provider_it->second;
        state.provider.quantity += allocation.quantity;
        state.reserved -= allocation.quantity;
    }
}

auto MatchingEngine::cancel_job(JobId id, TimePoint now) -> bool {
    std::unique_lock lock(mutex_);
    (void)expire_locked(now);
    const auto it = reservations_.find(id);
    if (it == reservations_.end()) {
        return false;
    }
    release_reservation(it->second);
    reservations_.erase(it);
    return true;
}

auto MatchingEngine::expire_locked(TimePoint now) -> std::size_t {
    std::size_t count = 0;
    while (!expirations_.empty() && expirations_.top().when <= now) {
        const auto expiration = expirations_.top();
        expirations_.pop();
        const auto it = reservations_.find(expiration.job_id);
        if (it == reservations_.end() || it->second.expires_at != expiration.when) {
            continue;
        }
        release_reservation(it->second);
        reservations_.erase(it);
        ++count;
    }
    return count;
}

auto MatchingEngine::expire_reservations(TimePoint now) -> std::size_t {
    std::unique_lock lock(mutex_);
    return expire_locked(now);
}

auto MatchingEngine::provider_state(ProviderId id) const -> std::optional<ProviderState> {
    std::shared_lock lock(mutex_);
    const auto it = providers_.find(id);
    if (it == providers_.end()) {
        return std::nullopt;
    }
    return it->second;
}

auto MatchingEngine::providers() const -> std::vector<ProviderState> {
    std::shared_lock lock(mutex_);
    std::vector<ProviderState> result;
    result.reserve(providers_.size());
    for (const auto& [id, state] : providers_) {
        (void)id;
        result.push_back(state);
    }
    std::ranges::sort(result, {}, [](const ProviderState& state) {
        return state.provider.id;
    });
    return result;
}

auto MatchingEngine::reservation(JobId id) const -> std::optional<Reservation> {
    std::shared_lock lock(mutex_);
    const auto it = reservations_.find(id);
    if (it == reservations_.end()) {
        return std::nullopt;
    }
    return it->second;
}

auto MatchingEngine::active_reservations() const -> std::vector<Reservation> {
    std::shared_lock lock(mutex_);
    std::vector<Reservation> result;
    result.reserve(reservations_.size());
    for (const auto& [id, reservation] : reservations_) {
        (void)id;
        result.push_back(reservation);
    }
    std::ranges::sort(result, {}, &Reservation::job_id);
    return result;
}

auto MatchingEngine::provider_count() const -> std::size_t {
    std::shared_lock lock(mutex_);
    return providers_.size();
}

auto MatchingEngine::reservation_count() const -> std::size_t {
    std::shared_lock lock(mutex_);
    return reservations_.size();
}

}  // namespace cme
