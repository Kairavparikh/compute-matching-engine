#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace cme {

using ProviderId = std::uint64_t;
using JobId = std::uint64_t;
using Quantity = std::uint32_t;
using PriceMicros = std::uint64_t;
using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

struct Provider {
    ProviderId id{};
    std::string gpu_type;
    std::string region;
    Quantity quantity{};
    PriceMicros price_per_gpu_hour{};

    auto operator==(const Provider&) const -> bool = default;
};

struct ProviderState {
    Provider provider;
    Quantity reserved{};

    [[nodiscard]] auto total_quantity() const noexcept -> std::uint64_t {
        return static_cast<std::uint64_t>(provider.quantity) + reserved;
    }

    auto operator==(const ProviderState&) const -> bool = default;
};

struct Job {
    JobId id{};
    std::string gpu_type;
    std::string region;
    Quantity quantity{};
    PriceMicros max_price_per_gpu_hour{};
    std::chrono::milliseconds duration{};
    bool allow_split{true};

    auto operator==(const Job&) const -> bool = default;
};

struct Allocation {
    ProviderId provider_id{};
    Quantity quantity{};
    PriceMicros price_per_gpu_hour{};

    auto operator==(const Allocation&) const -> bool = default;
};

struct Reservation {
    JobId job_id{};
    std::vector<Allocation> allocations;
    TimePoint expires_at{};
    std::uint64_t total_cost_micros{};

    auto operator==(const Reservation&) const -> bool = default;
};

enum class MatchStatus {
    accepted,
    invalid_job,
    duplicate_job,
    insufficient_capacity,
    price_exceeded,
    cost_overflow
};

struct MatchResult {
    MatchStatus status{MatchStatus::invalid_job};
    std::vector<Allocation> allocations;
    std::uint64_t total_cost_micros{};
    TimePoint expires_at{};

    [[nodiscard]] auto accepted() const noexcept -> bool {
        return status == MatchStatus::accepted;
    }
};

[[nodiscard]] auto to_string(MatchStatus status) -> const char*;

}  // namespace cme
