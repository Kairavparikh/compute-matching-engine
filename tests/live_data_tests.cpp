#include "cme/live_data.hpp"

#include <chrono>
#include <atomic>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;

#define CHECK(expression)                                                        \
    do {                                                                         \
        if (!(expression)) {                                                     \
            std::cerr << __FILE__ << ':' << __LINE__                             \
                      << " CHECK failed: " #expression "\n";                    \
            ++failures;                                                          \
        }                                                                        \
    } while (false)

constexpr std::string_view body =
    "resource_id,gpu_type,quantity,region,price_micros,latency_us,"
    "reliability_bps,nvlink,infiniband,rack,fault_domain\n"
    "node-a,H100,8,us-east-1,0,45,9980,1,1,rack-a,zone-a\n"
    "node-b,A100,4,us-west-2,2500000,80,9750,0,1,rack-b,zone-b\n";

auto envelope(
    std::string_view secret,
    cme::UnixMillis issued = 1'000'000,
    cme::UnixMillis expires = 1'120'000,
    std::string nonce = "0123456789abcdef0123456789abcdef")
    -> std::string {
    const auto metadata =
        "CME-INVENTORY-V1\n"
        "issuer=provider-test\n"
        "key_id=primary-2026\n"
        "issued_at_ms=" + std::to_string(issued) + "\n"
        "expires_at_ms=" + std::to_string(expires) + "\n"
        "nonce=" + nonce + "\n";
    const auto signature =
        cme::hmac_sha256_hex(secret, metadata + "\n" + std::string(body));
    return metadata + "signature=" + signature + "\n\n" + std::string(body);
}

void hmac_matches_standard_vectors() {
    std::string key(20, static_cast<char>(0x0b));
    CHECK(cme::hmac_sha256_hex(key, "Hi There") ==
          "b0344c61d8db38535ca8afceaf0bf12b"
          "881dc200c9833da726e9376c2e32cff7");
    CHECK(cme::hmac_sha256_hex("Jefe", "what do ya want for nothing?") ==
          "5bdcc146bf60754e6a042426089575c7"
          "5a003f089d2739839dec58b964ec3843");
}

void verifies_fresh_inventory_and_blocks_replay() {
    constexpr std::string_view secret = "correct horse battery staple";
    auto document = envelope(secret);
    std::istringstream input(document);
    cme::InventoryReplayGuard guard;
    const cme::InventoryVerificationOptions options{
        .now_ms = 1'060'000,
        .expected_issuer = "provider-test",
        .expected_key_id = "primary-2026",
    };
    const auto snapshot =
        cme::load_authenticated_inventory(input, secret, options, &guard);
    CHECK(snapshot.signature_verified);
    CHECK(snapshot.key_id == "primary-2026");
    CHECK(snapshot.providers.size() == 2);
    CHECK(snapshot.providers[0].gpu_type == "H100");
    CHECK(snapshot.providers[0].quantity == 8);
    CHECK(snapshot.providers[0].price_per_gpu_hour == 0);
    CHECK(snapshot.providers[1].price_per_gpu_hour == 2'500'000);
    CHECK(guard.size() == 1);

    std::istringstream replay(document);
    try {
        (void)cme::load_authenticated_inventory(
            replay, secret, options, &guard);
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }
}

void replay_guard_is_thread_safe() {
    cme::InventoryReplayGuard guard;
    std::atomic<int> accepted{};
    std::vector<std::thread> workers;
    for (int index = 0; index < 16; ++index) {
        workers.emplace_back([&] {
            if (guard.accept("issuer", "same-nonce")) {
                ++accepted;
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    CHECK(accepted == 1);
    CHECK(guard.size() == 1);
}

void rejects_tampering_staleness_and_wrong_issuer() {
    constexpr std::string_view secret = "test-key-at-least-16";
    auto tampered = envelope(secret);
    tampered.replace(tampered.find("H100"), 4, "H200");
    std::istringstream tampered_input(tampered);
    try {
        (void)cme::load_authenticated_inventory(
            tampered_input, secret, {.now_ms = 1'060'000});
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }

    std::istringstream stale(envelope(secret));
    try {
        (void)cme::load_authenticated_inventory(
            stale, secret, {.now_ms = 2'000'000});
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }

    std::istringstream wrong_issuer(envelope(secret));
    try {
        (void)cme::load_authenticated_inventory(
            wrong_issuer,
            secret,
            {.now_ms = 1'060'000, .expected_issuer = "someone-else"});
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }

    std::istringstream oversized(envelope(secret));
    try {
        (void)cme::load_authenticated_inventory(
            oversized,
            secret,
            {.now_ms = 1'060'000, .maximum_document_bytes = 32});
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }
}

void loads_and_applies_cheapest_unambiguous_catalog_quotes() {
    std::istringstream catalog_input(
        "source,sku,gpu_type,region,currency,price_micros_per_gpu_hour,"
        "effective_at_ms,collected_at_ms\n"
        "aws,old,H100,us-east-1,USD,3000000,900000,1000000\n"
        "aws,new,H100,us-east-1,USD,2750000,950000,1000000\n"
        "google,g1,A100,us-west-2,USD,2200000,950000,1000000\n");
    const auto catalog = cme::load_price_catalog_csv(catalog_input);
    CHECK(catalog.quotes.size() == 3);
    CHECK(catalog.newest_collection_ms == 1'000'000);
    cme::validate_price_catalog_freshness(
        catalog, 1'060'000, std::chrono::minutes(5));

    constexpr std::string_view secret = "catalog-test-secret";
    std::istringstream inventory_input(envelope(secret));
    auto snapshot = cme::load_authenticated_inventory(
        inventory_input, secret, {.now_ms = 1'060'000});
    CHECK(cme::apply_price_catalog(snapshot.providers, catalog) == 1);
    CHECK(snapshot.providers[0].price_per_gpu_hour == 2'750'000);
    CHECK(snapshot.providers[1].price_per_gpu_hour == 2'500'000);
    CHECK(cme::apply_price_catalog(snapshot.providers, catalog, true) == 2);
    CHECK(snapshot.providers[1].price_per_gpu_hour == 2'200'000);

    try {
        cme::validate_price_catalog_freshness(
            catalog, 2'000'000, std::chrono::minutes(5));
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }

    std::istringstream ambiguous_input(
        "source,sku,gpu_type,region,currency,price_micros_per_gpu_hour,"
        "effective_at_ms,collected_at_ms\n"
        "aws,a,H100,us-east-1,USD,2700000,950000,1000000\n"
        "google,g,H100,us-east-1,USD,2600000,950000,1000000\n");
    const auto ambiguous = cme::load_price_catalog_csv(ambiguous_input);
    try {
        (void)cme::apply_price_catalog(
            snapshot.providers, ambiguous, true);
        CHECK(false);
    } catch (const std::runtime_error&) {
        CHECK(true);
    }
}

void loads_normalized_scheduled_workload() {
    std::istringstream input(
        "job_id,arrival_ms,gpu_type,quantity,duration_ms,preferred_region,"
        "max_price_micros,allow_split,max_providers,priority,max_wait_ms,"
        "allow_region_fallback,require_nvlink,require_infiniband,"
        "max_latency_us,min_fault_domains\n"
        "1,10,A100|H100,8,60000,us-east-1,4000000,1,2,7,500,1,0,1,100,1\n");
    const auto workload = cme::load_scheduled_workload_csv(input);
    CHECK(workload.size() == 1);
    CHECK(workload[0].job.id == 1);
    CHECK(workload[0].job.gpu_type == "A100");
    CHECK(workload[0].acceptable_gpu_types.size() == 2);
    CHECK(workload[0].job.priority == 7);
    CHECK(workload[0].allow_region_fallback);
}

}  // namespace

int main() {
    hmac_matches_standard_vectors();
    verifies_fresh_inventory_and_blocks_replay();
    replay_guard_is_thread_safe();
    rejects_tampering_staleness_and_wrong_issuer();
    loads_and_applies_cheapest_unambiguous_catalog_quotes();
    loads_normalized_scheduled_workload();
    if (failures == 0) {
        std::cout << "All live data tests passed\n";
        return 0;
    }
    std::cerr << failures << " live data test(s) failed\n";
    return 1;
}
