#include "cme/auction.hpp"

#include <algorithm>

namespace cme {

auto UniformPriceAuction::clear(
    std::vector<DemandBid> bids,
    std::vector<SupplyAsk> asks) const -> AuctionResult {
    std::erase_if(bids, [](const DemandBid& bid) {
        return bid.job_id == 0 || bid.quantity == 0 || bid.max_price == 0;
    });
    std::erase_if(asks, [](const SupplyAsk& ask) {
        return ask.provider_id == 0 || ask.quantity == 0 || ask.min_price == 0;
    });
    std::ranges::sort(bids, [](const DemandBid& left, const DemandBid& right) {
        if (left.max_price != right.max_price) {
            return left.max_price > right.max_price;
        }
        return left.job_id < right.job_id;
    });
    std::ranges::sort(asks, [](const SupplyAsk& left, const SupplyAsk& right) {
        if (left.min_price != right.min_price) {
            return left.min_price < right.min_price;
        }
        return left.provider_id < right.provider_id;
    });

    AuctionResult result;
    std::size_t bid_index = 0;
    std::size_t ask_index = 0;
    while (bid_index < bids.size() && ask_index < asks.size()) {
        auto& bid = bids[bid_index];
        auto& ask = asks[ask_index];
        if (bid.max_price < ask.min_price) {
            break;
        }
        const auto quantity = std::min(bid.quantity, ask.quantity);
        result.clearing_price =
            ask.min_price + (bid.max_price - ask.min_price) / 2;
        result.trades.push_back(
            {bid.job_id, ask.provider_id, quantity, result.clearing_price});
        result.matched_quantity += quantity;
        bid.quantity -= quantity;
        ask.quantity -= quantity;
        bid_index += bid.quantity == 0 ? 1U : 0U;
        ask_index += ask.quantity == 0 ? 1U : 0U;
    }
    for (auto& trade : result.trades) {
        trade.clearing_price = result.clearing_price;
    }
    return result;
}

}  // namespace cme
