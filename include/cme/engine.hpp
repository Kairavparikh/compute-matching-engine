#pragma once

#include "cme/types.hpp"

#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <set>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cme {

class MatchingEngine {
public:
    MatchingEngine() = default;
    MatchingEngine(const MatchingEngine&) = delete;
    auto operator=(const MatchingEngine&) -> MatchingEngine& = delete;

    [[nodiscard]] auto add_provider(Provider provider) -> bool;
    [[nodiscard]] auto remove_provider(ProviderId id) -> bool;
    [[nodiscard]] auto update_provider(Provider provider) -> bool;

    [[nodiscard]] auto submit_job(const Job& job, TimePoint now = Clock::now()) -> MatchResult;
    [[nodiscard]] auto cancel_job(JobId id, TimePoint now = Clock::now()) -> bool;
    [[nodiscard]] auto expire_reservations(TimePoint now = Clock::now()) -> std::size_t;

    [[nodiscard]] auto provider_state(ProviderId id) const -> std::optional<ProviderState>;
    [[nodiscard]] auto providers() const -> std::vector<ProviderState>;
    [[nodiscard]] auto reservation(JobId id) const -> std::optional<Reservation>;
    [[nodiscard]] auto active_reservations() const -> std::vector<Reservation>;

    [[nodiscard]] auto provider_count() const -> std::size_t;
    [[nodiscard]] auto reservation_count() const -> std::size_t;

private:
    struct MarketKey {
        std::string gpu_type;
        std::string region;

        auto operator<(const MarketKey& other) const noexcept -> bool {
            if (gpu_type != other.gpu_type) {
                return gpu_type < other.gpu_type;
            }
            return region < other.region;
        }
        auto operator==(const MarketKey&) const -> bool = default;
    };

    struct Quote {
        PriceMicros price{};
        ProviderId id{};

        auto operator<(const Quote& other) const noexcept -> bool {
            if (price != other.price) {
                return price < other.price;
            }
            return id < other.id;
        }
    };

    struct Expiration {
        TimePoint when{};
        JobId job_id{};

        auto operator>(const Expiration& other) const noexcept -> bool {
            if (when != other.when) {
                return when > other.when;
            }
            return job_id > other.job_id;
        }
    };

    [[nodiscard]] static auto valid_provider(const Provider& provider) -> bool;
    [[nodiscard]] static auto valid_job(const Job& job) -> bool;
    [[nodiscard]] static auto key_for(const Provider& provider) -> MarketKey;
    void index_provider(const Provider& provider);
    void unindex_provider(const Provider& provider);
    void release_reservation(const Reservation& reservation);
    [[nodiscard]] auto expire_locked(TimePoint now) -> std::size_t;

    mutable std::shared_mutex mutex_;
    std::unordered_map<ProviderId, ProviderState> providers_;
    std::map<MarketKey, std::set<Quote>> markets_;
    std::unordered_map<JobId, Reservation> reservations_;
    std::unordered_set<JobId> seen_jobs_;
    std::priority_queue<Expiration, std::vector<Expiration>, std::greater<>> expirations_;
};

}  // namespace cme
