#include "cme/engine.hpp"

#include <algorithm>
#include <limits>

namespace cme {

auto to_string(MatchStatus status) -> const char* {
    switch (status) {
        case MatchStatus::accepted: return "accepted";
        case MatchStatus::invalid_job: return "invalid_job";
        case MatchStatus::duplicate_job: return "duplicate_job";
        case MatchStatus::insufficient_capacity: return "insufficient_capacity";
        case MatchStatus::price_exceeded: return "price_exceeded";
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
           job.duration.count() > 0;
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
        it->second.provider.region != provider.region;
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

    // Prefer a single provider, preserving locality and minimizing fragmentation.
    for (const auto& quote : market_it->second) {
        const auto& state = providers_.at(quote.id);
        if (state.provider.quantity != 0) {
            any_inventory = true;
        }
        if (quote.price > job.max_price_per_gpu_hour) {
            break;
        }
        if (state.provider.quantity >= job.quantity) {
            plan.push_back({quote.id, job.quantity, quote.price});
            remaining = 0;
            break;
        }
    }

    if (remaining != 0 && job.allow_split) {
        plan.clear();
        remaining = job.quantity;
        for (const auto& quote : market_it->second) {
            if (quote.price > job.max_price_per_gpu_hour) {
                break;
            }
            const auto& state = providers_.at(quote.id);
            const auto allocated = std::min(remaining, state.provider.quantity);
            if (allocated != 0) {
                plan.push_back({quote.id, allocated, quote.price});
                remaining -= allocated;
            }
            if (remaining == 0) {
                break;
            }
        }
    }

    if (remaining != 0) {
        const auto status = any_inventory
            ? MatchStatus::price_exceeded
            : MatchStatus::insufficient_capacity;
        // If some affordable capacity existed but was insufficient, capacity is the cause.
        bool affordable_inventory = false;
        for (const auto& quote : market_it->second) {
            if (quote.price > job.max_price_per_gpu_hour) {
                break;
            }
            affordable_inventory |= providers_.at(quote.id).provider.quantity != 0;
        }
        return {.status = affordable_inventory ? MatchStatus::insufficient_capacity : status};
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
