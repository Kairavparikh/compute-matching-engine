#include "cme/prediction_market.hpp"

#include <algorithm>
#include <limits>

namespace cme {
namespace {

auto checked_product(
    std::uint64_t left,
    std::uint64_t right,
    std::uint64_t& result) -> bool {
    if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left) {
        return false;
    }
    result = left * right;
    return true;
}

template <typename Book>
auto open_shares(const Book& book) -> std::uint64_t {
    std::uint64_t shares = 0;
    for (const auto& [price, orders] : book) {
        (void)price;
        for (const auto& order : orders) {
            shares += order.remaining;
        }
    }
    return shares;
}

}  // namespace

auto ComputePredictionMarket::deposit(
    std::string user,
    std::uint64_t micros) -> bool {
    if (user.empty() || micros == 0) {
        return false;
    }
    std::lock_guard lock(mutex_);
    auto& current = balances_[std::move(user)];
    if (current > std::numeric_limits<std::uint64_t>::max() - micros) {
        return false;
    }
    current += micros;
    return true;
}

auto ComputePredictionMarket::balance(const std::string& user) const
    -> std::uint64_t {
    std::lock_guard lock(mutex_);
    const auto it = balances_.find(user);
    return it == balances_.end() ? 0 : it->second;
}

auto ComputePredictionMarket::create_market(PredictionMarketSpec spec) -> bool {
    if (spec.id == 0 || spec.gpu_type.empty() || spec.region.empty() ||
        spec.demand_threshold == 0) {
        return false;
    }
    std::lock_guard lock(mutex_);
    const auto id = spec.id;
    return markets_.emplace(id, Market{.spec = std::move(spec)}).second;
}

auto ComputePredictionMarket::place_order(
    PredictionMarketId market_id,
    std::string user,
    PredictionOutcome outcome,
    PriceMicros max_price,
    std::uint64_t shares,
    TimePoint now) -> PredictionOrderResult {
    if (user.empty() || shares == 0 || max_price == 0 ||
        max_price >= prediction_payout_micros ||
        shares > std::numeric_limits<std::uint64_t>::max() /
                     prediction_payout_micros) {
        return {.status = PredictionOrderStatus::invalid_order};
    }
    std::uint64_t escrow{};
    if (!checked_product(max_price, shares, escrow)) {
        return {.status = PredictionOrderStatus::invalid_order};
    }

    std::lock_guard lock(mutex_);
    const auto market_it = markets_.find(market_id);
    if (market_it == markets_.end()) {
        return {.status = PredictionOrderStatus::market_not_found};
    }
    auto& market = market_it->second;
    if (market.settled || now >= market.spec.closes_at) {
        return {.status = PredictionOrderStatus::market_closed};
    }
    auto balance_it = balances_.find(user);
    if (balance_it == balances_.end() || balance_it->second < escrow) {
        return {.status = PredictionOrderStatus::insufficient_balance};
    }

    balance_it->second -= escrow;
    const auto order_id = next_order_id_++;
    auto& book = outcome == PredictionOutcome::yes
        ? market.yes_bids
        : market.no_bids;
    book[max_price].push_back({order_id, std::move(user), max_price, shares});

    PredictionOrderResult result{
        .status = PredictionOrderStatus::accepted,
        .order_id = order_id,
    };
    match(market, result.fills);
    return result;
}

void ComputePredictionMarket::match(
    Market& market,
    std::vector<PredictionFill>& fills) {
    while (!market.yes_bids.empty() && !market.no_bids.empty()) {
        auto yes_it = market.yes_bids.begin();
        auto no_it = market.no_bids.begin();
        if (yes_it->first + no_it->first < prediction_payout_micros) {
            break;
        }
        auto& yes = yes_it->second.front();
        auto& no = no_it->second.front();
        const auto shares = std::min(yes.remaining, no.remaining);
        const auto lowest_yes_price = prediction_payout_micros - no.max_price;
        const auto yes_price =
            lowest_yes_price + (yes.max_price - lowest_yes_price) / 2;
        const auto no_price = prediction_payout_micros - yes_price;

        balances_[yes.user] += (yes.max_price - yes_price) * shares;
        balances_[no.user] += (no.max_price - no_price) * shares;
        market.positions[yes.user].yes += shares;
        market.positions[no.user].no += shares;
        market.collateral += prediction_payout_micros * shares;
        market.last_yes_price = yes_price;
        fills.push_back({
            yes.id,
            no.id,
            yes.user,
            no.user,
            shares,
            yes_price,
            no_price,
        });

        yes.remaining -= shares;
        no.remaining -= shares;
        if (yes.remaining == 0) {
            yes_it->second.pop_front();
            if (yes_it->second.empty()) {
                market.yes_bids.erase(yes_it);
            }
        }
        if (no.remaining == 0) {
            no_it->second.pop_front();
            if (no_it->second.empty()) {
                market.no_bids.erase(no_it);
            }
        }
    }
}

void ComputePredictionMarket::refund_book(
    Book& book,
    std::unordered_map<std::string, std::uint64_t>& balances) {
    for (const auto& [price, orders] : book) {
        for (const auto& order : orders) {
            balances[order.user] += price * order.remaining;
        }
    }
    book.clear();
}

auto ComputePredictionMarket::settle(
    PredictionMarketId market_id,
    std::uint64_t observed_demand,
    TimePoint now) -> bool {
    std::lock_guard lock(mutex_);
    const auto it = markets_.find(market_id);
    if (it == markets_.end() || it->second.settled ||
        now < it->second.spec.closes_at) {
        return false;
    }
    auto& market = it->second;
    refund_book(market.yes_bids, balances_);
    refund_book(market.no_bids, balances_);
    market.outcome = observed_demand >= market.spec.demand_threshold
        ? PredictionOutcome::yes
        : PredictionOutcome::no;
    for (const auto& [user, position] : market.positions) {
        const auto winning_shares = *market.outcome == PredictionOutcome::yes
            ? position.yes
            : position.no;
        balances_[user] += prediction_payout_micros * winning_shares;
    }
    market.collateral = 0;
    market.settled = true;
    return true;
}

auto ComputePredictionMarket::market(PredictionMarketId id) const
    -> std::optional<PredictionMarketSnapshot> {
    std::lock_guard lock(mutex_);
    const auto it = markets_.find(id);
    if (it == markets_.end()) {
        return std::nullopt;
    }
    const auto& market = it->second;
    return PredictionMarketSnapshot{
        .spec = market.spec,
        .settled = market.settled,
        .outcome = market.outcome,
        .last_yes_price = market.last_yes_price,
        .best_yes_bid =
            market.yes_bids.empty() ? 0 : market.yes_bids.begin()->first,
        .best_no_bid =
            market.no_bids.empty() ? 0 : market.no_bids.begin()->first,
        .open_yes_shares = open_shares(market.yes_bids),
        .open_no_shares = open_shares(market.no_bids),
        .collateral_micros = market.collateral,
    };
}

}  // namespace cme
