#include "cme/live_data.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

namespace {

auto unix_millis_now() -> cme::UnixMillis {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void usage() {
    std::cerr
        << "Usage: cme_live_data verify <inventory.snapshot> [catalog.csv]\n"
           "Environment:\n"
           "  CME_PROVIDER_HMAC_KEY  required shared secret\n"
           "  CME_EXPECTED_ISSUER    optional exact issuer constraint\n"
           "  CME_EXPECTED_KEY_ID    optional signing-key constraint\n"
           "  CME_NONCE_LEDGER       optional persistent replay ledger\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3 || std::string_view(argv[1]) != "verify") {
        usage();
        return 2;
    }
    const auto* secret = std::getenv("CME_PROVIDER_HMAC_KEY");
    if (secret == nullptr || std::string_view(secret).empty()) {
        std::cerr << "CME_PROVIDER_HMAC_KEY is required\n";
        return 2;
    }
    std::ifstream inventory_file;
    std::istream* inventory_input = &std::cin;
    if (std::string_view(argv[2]) != "-") {
        inventory_file.open(argv[2]);
        if (!inventory_file) {
            std::cerr << "Unable to open inventory snapshot\n";
            return 2;
        }
        inventory_input = &inventory_file;
    }

    cme::InventoryReplayGuard replay_guard;
    const auto* ledger_path = std::getenv("CME_NONCE_LEDGER");
    if (ledger_path != nullptr && std::string_view(ledger_path).empty()) {
        ledger_path = nullptr;
    }
    if (ledger_path != nullptr) {
        std::ifstream ledger(ledger_path);
        std::string line;
        while (std::getline(ledger, line)) {
            const auto separator = line.find(',');
            if (separator != std::string::npos) {
                (void)replay_guard.accept(
                    std::string_view(line).substr(0, separator),
                    std::string_view(line).substr(separator + 1));
            }
        }
    }

    try {
        cme::InventoryVerificationOptions options{.now_ms = unix_millis_now()};
        if (const auto* issuer = std::getenv("CME_EXPECTED_ISSUER");
            issuer != nullptr) {
            options.expected_issuer = issuer;
        }
        if (const auto* key_id = std::getenv("CME_EXPECTED_KEY_ID");
            key_id != nullptr) {
            options.expected_key_id = key_id;
        }
        auto snapshot = cme::load_authenticated_inventory(
            *inventory_input, secret, options, &replay_guard);
        std::size_t priced = 0;
        if (argc > 3) {
            std::ifstream catalog_input(argv[3]);
            if (!catalog_input) {
                std::cerr << "Unable to open price catalog\n";
                return 2;
            }
            const auto catalog = cme::load_price_catalog_csv(catalog_input);
            cme::validate_price_catalog_freshness(
                catalog, options.now_ms);
            priced = cme::apply_price_catalog(snapshot.providers, catalog);
        }
        if (ledger_path != nullptr) {
            std::ofstream ledger(ledger_path, std::ios::app);
            if (!ledger) {
                throw std::runtime_error("unable to update nonce ledger");
            }
            ledger << snapshot.issuer << ',' << snapshot.nonce << '\n';
        }

        std::cerr
            << "issuer=" << snapshot.issuer
            << " key_id=" << snapshot.key_id
            << " issued_at_ms=" << snapshot.issued_at_ms
            << " expires_at_ms=" << snapshot.expires_at_ms
            << " signature=verified"
            << " providers=" << snapshot.providers.size()
            << " catalog_prices_applied=" << priced << '\n';
        std::cout
            << "provider_id,gpu_type,region,quantity,price_micros,"
               "latency_us,reliability_bps,nvlink,infiniband,rack,"
               "fault_domain\n";
        for (const auto& provider : snapshot.providers) {
            std::cout
                << provider.id << ',' << provider.gpu_type << ','
                << provider.region << ',' << provider.quantity << ','
                << provider.price_per_gpu_hour << ','
                << provider.latency_us << ','
                << provider.reliability_bps << ','
                << provider.supports_nvlink << ','
                << provider.supports_infiniband << ','
                << provider.rack << ',' << provider.fault_domain << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << "Live data verification failed: " << error.what() << '\n';
        return 1;
    }
}
