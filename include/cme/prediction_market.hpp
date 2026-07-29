#pragma once

#include "cme/types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cme {

using PredictionMarketId = std::uint64_t;
using PredictionOrderId = std::uint64_t;

inline constexpr PriceMicros prediction_payout_micros = 1'000'000;

enum class PredictionOutcome {
    yes,
    no
};

struct PredictionMarketSpec {
    PredictionMarketId id{};
    std::string gpu_type;
    std::string region;
    std::uint64_t demand_threshold{};
    TimePoint closes_at{};
};

struct PredictionFill {
    PredictionOrderId yes_order_id{};
    PredictionOrderId no_order_id{};
    std::string yes_user;
    std::string no_user;
    std::uint64_t shares{};
    PriceMicros yes_price{};
    PriceMicros no_price{};
};

enum class PredictionOrderStatus {
    accepted,
    invalid_order,
    market_not_found,
    market_closed,
    insufficient_balance
};

struct PredictionOrderResult {
    PredictionOrderStatus status{PredictionOrderStatus::invalid_order};
    PredictionOrderId order_id{};
    std::vector<PredictionFill> fills;
};

struct PredictionMarketSnapshot {
    PredictionMarketSpec spec;
    bool settled{};
    std::optional<PredictionOutcome> outcome;
    PriceMicros last_yes_price{prediction_payout_micros / 2};
    PriceMicros best_yes_bid{};
    PriceMicros best_no_bid{};
    std::uint64_t open_yes_shares{};
    std::uint64_t open_no_shares{};
    std::uint64_t collateral_micros{};
};

class ComputePredictionMarket {
public:
    [[nodiscard]] auto deposit(std::string user, std::uint64_t micros) -> bool;
    [[nodiscard]] auto balance(const std::string& user) const -> std::uint64_t;
    [[nodiscard]] auto create_market(PredictionMarketSpec spec) -> bool;

    [[nodiscard]] auto place_order(
        PredictionMarketId market_id,
        std::string user,
        PredictionOutcome outcome,
        PriceMicros max_price,
        std::uint64_t shares,
        TimePoint now) -> PredictionOrderResult;

    [[nodiscard]] auto settle(
        PredictionMarketId market_id,
        std::uint64_t observed_demand,
        TimePoint now) -> bool;
    [[nodiscard]] auto market(PredictionMarketId id) const
        -> std::optional<PredictionMarketSnapshot>;

private:
    struct Order {
        PredictionOrderId id{};
        std::string user;
        PriceMicros max_price{};
        std::uint64_t remaining{};
    };

    using Book = std::map<
        PriceMicros,
        std::deque<Order>,
        std::greater<PriceMicros>>;

    struct Position {
        std::uint64_t yes{};
        std::uint64_t no{};
    };

    struct Market {
        PredictionMarketSpec spec;
        Book yes_bids;
        Book no_bids;
        std::unordered_map<std::string, Position> positions;
        bool settled{};
        std::optional<PredictionOutcome> outcome;
        PriceMicros last_yes_price{prediction_payout_micros / 2};
        std::uint64_t collateral{};
    };

    void match(Market& market, std::vector<PredictionFill>& fills);
    static void refund_book(
        Book& book,
        std::unordered_map<std::string, std::uint64_t>& balances);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::uint64_t> balances_;
    std::unordered_map<PredictionMarketId, Market> markets_;
    PredictionOrderId next_order_id_{1};
};

}  // namespace cme
