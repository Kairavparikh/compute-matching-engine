#pragma once

#include "cme/types.hpp"
#include "cme/scheduler.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace cme {

using UnixMillis = std::int64_t;

struct PriceQuote {
    std::string source;
    std::string sku;
    std::string gpu_type;
    std::string region;
    std::string currency{"USD"};
    PriceMicros price_per_gpu_hour{};
    UnixMillis effective_at_ms{};
    UnixMillis collected_at_ms{};
};

struct PriceCatalogSnapshot {
    std::vector<PriceQuote> quotes;
    UnixMillis newest_collection_ms{};
};

struct InventorySnapshot {
    std::string issuer;
    std::string key_id;
    std::string nonce;
    UnixMillis issued_at_ms{};
    UnixMillis expires_at_ms{};
    bool signature_verified{};
    std::vector<Provider> providers;
};

struct InventoryVerificationOptions {
    UnixMillis now_ms{};
    std::chrono::milliseconds allowed_clock_skew{std::chrono::seconds(30)};
    std::chrono::milliseconds maximum_lifetime{std::chrono::minutes(5)};
    std::size_t maximum_document_bytes{16U * 1024U * 1024U};
    std::string expected_issuer;
    std::string expected_key_id;
};

class InventoryReplayGuard {
public:
    [[nodiscard]] auto accept(
        std::string_view issuer,
        std::string_view nonce) -> bool;

    [[nodiscard]] auto size() const -> std::size_t;

private:
    mutable std::mutex mutex_;
    std::unordered_set<std::string> seen_;
};

[[nodiscard]] auto hmac_sha256_hex(
    std::string_view key,
    std::string_view message) -> std::string;

[[nodiscard]] auto load_authenticated_inventory(
    std::istream& input,
    std::string_view shared_secret,
    const InventoryVerificationOptions& options,
    InventoryReplayGuard* replay_guard = nullptr) -> InventorySnapshot;

[[nodiscard]] auto load_price_catalog_csv(std::istream& input)
    -> PriceCatalogSnapshot;

[[nodiscard]] auto load_scheduled_workload_csv(std::istream& input)
    -> std::vector<ScheduledJob>;

void validate_price_catalog_freshness(
    const PriceCatalogSnapshot& catalog,
    UnixMillis now_ms,
    std::chrono::milliseconds maximum_age = std::chrono::hours(24),
    std::chrono::milliseconds allowed_clock_skew = std::chrono::seconds(30));

// Applies the cheapest current USD quote from one unambiguous catalog source
// for each exact GPU-type/region pair. A provider's non-zero price remains
// authoritative unless overwrite_provider_prices is true.
[[nodiscard]] auto apply_price_catalog(
    std::vector<Provider>& providers,
    const PriceCatalogSnapshot& catalog,
    bool overwrite_provider_prices = false) -> std::size_t;

}  // namespace cme
