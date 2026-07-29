#pragma once

#include "cme/engine.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cme {

class ShardedMatchingEngine {
public:
    explicit ShardedMatchingEngine(std::size_t shard_count);

    ShardedMatchingEngine(const ShardedMatchingEngine&) = delete;
    auto operator=(const ShardedMatchingEngine&) -> ShardedMatchingEngine& = delete;

    [[nodiscard]] auto add_provider(Provider provider) -> bool;
    [[nodiscard]] auto remove_provider(ProviderId id) -> bool;
    [[nodiscard]] auto update_provider(Provider provider) -> bool;

    [[nodiscard]] auto submit_job(const Job& job, TimePoint now = Clock::now())
        -> MatchResult;
    [[nodiscard]] auto cancel_job(JobId id, TimePoint now = Clock::now()) -> bool;
    [[nodiscard]] auto expire_reservations(TimePoint now = Clock::now()) -> std::size_t;

    [[nodiscard]] auto provider_state(ProviderId id) const
        -> std::optional<ProviderState>;
    [[nodiscard]] auto active_reservations() const -> std::vector<Reservation>;
    [[nodiscard]] auto provider_count() const -> std::size_t;
    [[nodiscard]] auto reservation_count() const -> std::size_t;
    [[nodiscard]] auto shard_count() const noexcept -> std::size_t;

private:
    [[nodiscard]] auto shard_for(
        std::string_view gpu_type,
        std::string_view region) const noexcept -> std::size_t;
    [[nodiscard]] static auto valid_job(const Job& job) -> bool;
    static constexpr std::size_t job_stripe_count_ = 64;

    struct JobStripe {
        mutable std::mutex mutex;
        std::unordered_set<JobId> seen_jobs;
        std::unordered_map<JobId, std::size_t> reservation_shards;
    };

    [[nodiscard]] auto job_stripe(JobId id) noexcept -> JobStripe&;
    [[nodiscard]] auto job_stripe(JobId id) const noexcept -> const JobStripe&;

    std::vector<std::unique_ptr<MatchingEngine>> shards_;
    mutable std::shared_mutex directory_mutex_;
    std::unordered_map<ProviderId, std::size_t> provider_shards_;
    std::array<JobStripe, job_stripe_count_> job_stripes_;
};

}  // namespace cme
