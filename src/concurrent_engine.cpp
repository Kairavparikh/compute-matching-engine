#include "cme/concurrent_engine.hpp"

#include "cme/hash.hpp"

#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace cme {

ShardedMatchingEngine::ShardedMatchingEngine(std::size_t shard_count) {
    if (shard_count == 0) {
        throw std::invalid_argument("shard_count must be positive");
    }
    shards_.reserve(shard_count);
    for (std::size_t index = 0; index < shard_count; ++index) {
        shards_.push_back(std::make_unique<MatchingEngine>());
    }
}

auto ShardedMatchingEngine::shard_for(
    std::string_view gpu_type,
    std::string_view region) const noexcept -> std::size_t {
    return static_cast<std::size_t>(
        market_hash(gpu_type, region) % shards_.size());
}

auto ShardedMatchingEngine::valid_job(const Job& job) -> bool {
    return job.id != 0 && !job.gpu_type.empty() && !job.region.empty() &&
           job.quantity != 0 && job.max_price_per_gpu_hour != 0 &&
           job.duration.count() > 0 && job.max_providers != 0 &&
           job.minimum_fault_domains != 0 &&
           job.minimum_fault_domains <= job.max_providers &&
           job.minimum_fault_domains <= job.quantity;
}

auto ShardedMatchingEngine::job_stripe(JobId id) noexcept -> JobStripe& {
    return job_stripes_[id % job_stripe_count_];
}

auto ShardedMatchingEngine::job_stripe(JobId id) const noexcept
    -> const JobStripe& {
    return job_stripes_[id % job_stripe_count_];
}

auto ShardedMatchingEngine::add_provider(Provider provider) -> bool {
    const auto shard = shard_for(provider.gpu_type, provider.region);
    const auto id = provider.id;
    std::unique_lock lock(directory_mutex_);
    if (provider_shards_.contains(id) ||
        !shards_[shard]->add_provider(std::move(provider))) {
        return false;
    }
    provider_shards_.emplace(id, shard);
    return true;
}

auto ShardedMatchingEngine::remove_provider(ProviderId id) -> bool {
    std::unique_lock lock(directory_mutex_);
    const auto it = provider_shards_.find(id);
    if (it == provider_shards_.end() || !shards_[it->second]->remove_provider(id)) {
        return false;
    }
    provider_shards_.erase(it);
    return true;
}

auto ShardedMatchingEngine::update_provider(Provider provider) -> bool {
    std::unique_lock lock(directory_mutex_);
    const auto it = provider_shards_.find(provider.id);
    if (it == provider_shards_.end()) {
        return false;
    }
    const auto old_shard = it->second;
    const auto new_shard = shard_for(provider.gpu_type, provider.region);
    if (old_shard == new_shard) {
        return shards_[old_shard]->update_provider(std::move(provider));
    }

    const auto old_state = shards_[old_shard]->provider_state(provider.id);
    if (!old_state.has_value() || old_state->reserved != 0 ||
        !shards_[old_shard]->remove_provider(provider.id)) {
        return false;
    }
    if (!shards_[new_shard]->add_provider(provider)) {
        (void)shards_[old_shard]->add_provider(old_state->provider);
        return false;
    }
    it->second = new_shard;
    return true;
}

auto ShardedMatchingEngine::submit_job(const Job& job, TimePoint now) -> MatchResult {
    if (!valid_job(job)) {
        return {.status = MatchStatus::invalid_job};
    }
    const auto shard = shard_for(job.gpu_type, job.region);
    {
        auto& stripe = job_stripe(job.id);
        std::lock_guard lock(stripe.mutex);
        if (!stripe.seen_jobs.insert(job.id).second) {
            return {.status = MatchStatus::duplicate_job};
        }
    }
    auto result = shards_[shard]->submit_job(job, now);
    if (result.accepted()) {
        auto& stripe = job_stripe(job.id);
        std::lock_guard lock(stripe.mutex);
        stripe.reservation_shards.emplace(job.id, shard);
    }
    return result;
}

auto ShardedMatchingEngine::cancel_job(JobId id, TimePoint now) -> bool {
    std::size_t shard{};
    {
        auto& stripe = job_stripe(id);
        std::lock_guard lock(stripe.mutex);
        const auto it = stripe.reservation_shards.find(id);
        if (it == stripe.reservation_shards.end()) {
            return false;
        }
        shard = it->second;
    }
    const auto cancelled = shards_[shard]->cancel_job(id, now);
    auto& stripe = job_stripe(id);
    std::lock_guard lock(stripe.mutex);
    stripe.reservation_shards.erase(id);
    return cancelled;
}

auto ShardedMatchingEngine::expire_reservations(TimePoint now) -> std::size_t {
    std::size_t expired = 0;
    for (auto& shard : shards_) {
        expired += shard->expire_reservations(now);
    }
    if (expired != 0) {
        for (auto& stripe : job_stripes_) {
            std::lock_guard lock(stripe.mutex);
            for (auto it = stripe.reservation_shards.begin();
                 it != stripe.reservation_shards.end();) {
                if (!shards_[it->second]->reservation(it->first).has_value()) {
                    it = stripe.reservation_shards.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    return expired;
}

auto ShardedMatchingEngine::provider_state(ProviderId id) const
    -> std::optional<ProviderState> {
    std::shared_lock lock(directory_mutex_);
    const auto it = provider_shards_.find(id);
    return it == provider_shards_.end()
        ? std::nullopt
        : shards_[it->second]->provider_state(id);
}

auto ShardedMatchingEngine::active_reservations() const
    -> std::vector<Reservation> {
    std::vector<Reservation> reservations;
    for (const auto& shard : shards_) {
        auto current = shard->active_reservations();
        reservations.insert(
            reservations.end(),
            std::make_move_iterator(current.begin()),
            std::make_move_iterator(current.end()));
    }
    std::ranges::sort(reservations, {}, &Reservation::job_id);
    return reservations;
}

auto ShardedMatchingEngine::provider_count() const -> std::size_t {
    std::shared_lock lock(directory_mutex_);
    return provider_shards_.size();
}

auto ShardedMatchingEngine::reservation_count() const -> std::size_t {
    std::size_t count = 0;
    for (const auto& shard : shards_) {
        count += shard->reservation_count();
    }
    return count;
}

auto ShardedMatchingEngine::shard_count() const noexcept -> std::size_t {
    return shards_.size();
}

}  // namespace cme
