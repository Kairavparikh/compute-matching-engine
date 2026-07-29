#pragma once

#include "cme/types.hpp"

#include <cstdint>
#include <vector>

namespace cme {

struct DemandBid {
    JobId job_id{};
    Quantity quantity{};
    PriceMicros max_price{};
};

struct SupplyAsk {
    ProviderId provider_id{};
    Quantity quantity{};
    PriceMicros min_price{};
};

struct AuctionTrade {
    JobId job_id{};
    ProviderId provider_id{};
    Quantity quantity{};
    PriceMicros clearing_price{};
};

struct AuctionResult {
    PriceMicros clearing_price{};
    std::uint64_t matched_quantity{};
    std::vector<AuctionTrade> trades;
};

class UniformPriceAuction {
public:
    [[nodiscard]] auto clear(
        std::vector<DemandBid> bids,
        std::vector<SupplyAsk> asks) const -> AuctionResult;
};

}  // namespace cme
