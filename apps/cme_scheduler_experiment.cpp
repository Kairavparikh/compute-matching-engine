#include "cme/live_data.hpp"
#include "cme/scheduler.hpp"
#include "cme/trace.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <string_view>
#include <vector>

namespace {

auto unix_millis_now() -> cme::UnixMillis {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

auto providers() -> std::vector<cme::Provider> {
    std::vector<cme::Provider> result;
    constexpr const char* gpu_types[] = {"H100", "A100"};
    constexpr const char* regions[] = {"us-east", "us-west"};
    cme::ProviderId id = 1;
    for (const auto* gpu : gpu_types) {
        for (const auto* region : regions) {
            for (std::uint32_t index = 0; index < 12; ++index) {
                cme::Provider provider{
                    .id = id++,
                    .gpu_type = gpu,
                    .region = region,
                    .quantity = 8U << (index % 4),
                    .price_per_gpu_hour = 1'800'000 + index * 90'000,
                    .supports_nvlink = index % 2 == 0,
                    .supports_infiniband = index % 3 != 0,
                    .latency_us = 120 - index * 8,
                    .rack = "rack-" + std::to_string(index),
                    .fault_domain = "zone-" + std::to_string(index % 3),
                    .reliability_bps = 9'000 + (index * 7 % 12) * 80,
                };
                result.push_back(std::move(provider));
            }
        }
    }
    return result;
}

auto workload(std::uint64_t count, std::uint64_t seed)
    -> std::vector<cme::ScheduledJob> {
    std::mt19937_64 random(seed);
    std::uniform_int_distribution<std::uint32_t> quantity(1, 32);
    std::uniform_int_distribution<std::uint32_t> duration(100, 2'000);
    std::uniform_int_distribution<std::uint32_t> budget(2'000'000, 3'200'000);
    std::vector<cme::ScheduledJob> result;
    result.reserve(count);
    for (std::uint64_t index = 0; index < count; ++index) {
        cme::Job job{
            .id = index + 1,
            .gpu_type = index % 3 == 0 ? "A100" : "H100",
            .region = index % 2 == 0 ? "us-east" : "us-west",
            .quantity = quantity(random),
            .max_price_per_gpu_hour = budget(random),
            .duration = std::chrono::milliseconds(duration(random)),
            .allow_split = index % 4 != 0,
            .allocation_policy = cme::AllocationPolicy::single_then_cheapest,
            .max_providers = 4,
            .priority = static_cast<std::uint32_t>(random() % 8),
        };
        if (index % 10 == 0) {
            job.require_nvlink = true;
        }
        if (index % 15 == 0) {
            job.require_infiniband = true;
        }
        result.push_back({
            std::move(job),
            std::chrono::milliseconds(static_cast<std::int64_t>(index * 15)),
            std::chrono::milliseconds(2'000),
            index % 5 == 0,
        });
    }
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<cme::Provider> experiment_providers;
    std::vector<cme::ScheduledJob> experiment_workload;

    if (argc > 1 && std::string_view(argv[1]) == "--live") {
        if (argc < 4) {
            std::cerr
                << "Usage: cme_scheduler_experiment --live "
                   "<inventory.snapshot> <jobs.csv> [catalog.csv]\n";
            return 2;
        }
        const auto* secret = std::getenv("CME_PROVIDER_HMAC_KEY");
        if (secret == nullptr || std::string_view(secret).empty()) {
            std::cerr << "CME_PROVIDER_HMAC_KEY is required\n";
            return 2;
        }
        std::ifstream inventory_input(argv[2]);
        std::ifstream workload_input(argv[3]);
        if (!inventory_input || !workload_input) {
            std::cerr << "Unable to open live inventory or workload\n";
            return 2;
        }
        try {
            cme::InventoryVerificationOptions options{
                .now_ms = unix_millis_now(),
            };
            if (const auto* issuer = std::getenv("CME_EXPECTED_ISSUER");
                issuer != nullptr) {
                options.expected_issuer = issuer;
            }
            if (const auto* key_id = std::getenv("CME_EXPECTED_KEY_ID");
                key_id != nullptr) {
                options.expected_key_id = key_id;
            }
            cme::InventoryReplayGuard guard;
            auto snapshot = cme::load_authenticated_inventory(
                inventory_input, secret, options, &guard);
            std::size_t catalog_prices = 0;
            if (argc > 4) {
                std::ifstream catalog_input(argv[4]);
                if (!catalog_input) {
                    std::cerr << "Unable to open live price catalog\n";
                    return 2;
                }
                const auto catalog =
                    cme::load_price_catalog_csv(catalog_input);
                cme::validate_price_catalog_freshness(
                    catalog, options.now_ms);
                catalog_prices = cme::apply_price_catalog(
                    snapshot.providers, catalog);
            }
            experiment_workload =
                cme::load_scheduled_workload_csv(workload_input);
            std::cerr
                << "data_source=authenticated-live-inventory"
                << " issuer=" << snapshot.issuer
                << " key_id=" << snapshot.key_id
                << " issued_at_ms=" << snapshot.issued_at_ms
                << " providers=" << snapshot.providers.size()
                << " jobs=" << experiment_workload.size()
                << " catalog_prices_applied=" << catalog_prices << '\n';
            experiment_providers = std::move(snapshot.providers);
        } catch (const std::exception& error) {
            std::cerr << "Live experiment input failed: "
                      << error.what() << '\n';
            return 2;
        }
    } else if (argc > 1 && std::string_view(argv[1]) == "--alibaba-v2023") {
        if (argc < 4) {
            std::cerr
                << "Usage: cme_scheduler_experiment --alibaba-v2023 "
                   "<nodes.csv> <pods.csv> [assumed_price_micros]\n";
            return 2;
        }
        std::ifstream node_input(argv[2]);
        std::ifstream pod_input(argv[3]);
        if (!node_input || !pod_input) {
            std::cerr << "Unable to open Alibaba trace input\n";
            return 2;
        }
        cme::AlibabaV2023Options options;
        if (argc > 4) {
            options.assumed_price_per_gpu_hour =
                std::strtoull(argv[4], nullptr, 10);
        }
        try {
            auto dataset =
                cme::load_alibaba_gpu_v2023(node_input, pod_input, options);
            std::cerr
                << "data_source=" << dataset.metadata.source
                << " snapshot=\"" << dataset.metadata.snapshot << '"'
                << " capacity_unit=" << dataset.metadata.capacity_unit
                << " providers=" << dataset.providers.size()
                << " jobs=" << dataset.workload.size()
                << " prices=" << (dataset.metadata.has_prices ? "observed" : "assumed")
                << " regions=" << (dataset.metadata.has_regions ? "observed" : "assumed")
                << '\n';
            experiment_providers = std::move(dataset.providers);
            experiment_workload = std::move(dataset.workload);
        } catch (const std::exception& error) {
            std::cerr << "Trace import failed: " << error.what() << '\n';
            return 2;
        }
    } else {
        const auto jobs =
            argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 10'000;
        const auto seed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 42;
        if (jobs == 0) {
            std::cerr
                << "Usage: cme_scheduler_experiment [jobs] [seed]\n"
                   "   or: cme_scheduler_experiment --alibaba-v2023 "
                   "<nodes.csv> <pods.csv> [assumed_price_micros]\n"
                   "   or: cme_scheduler_experiment --live "
                   "<inventory.snapshot> <jobs.csv> [catalog.csv]\n";
            return 2;
        }
        std::cerr << "data_source=deterministic-synthetic"
                  << " seed=" << seed << " jobs=" << jobs << '\n';
        experiment_providers = providers();
        experiment_workload = workload(jobs, seed);
    }

    const auto results = cme::replay_all_policies(
        experiment_providers, experiment_workload);
    std::cout
        << "policy,jobs,scheduled,acceptance_pct,utilization_pct,"
           "fragmentation_pct,reliability_pct,avg_wait_ms,"
           "provider_latency_us,avg_providers,total_cost_micros,"
           "scheduling_ns,throughput_jobs_sec\n";
    for (const auto& result : results) {
        const auto& metrics = result.metrics;
        std::cout << cme::to_string(result.policy) << ','
                  << metrics.jobs << ','
                  << metrics.scheduled << ','
                  << std::fixed << std::setprecision(2)
                  << metrics.acceptance_bps / 100.0 << ','
                  << metrics.utilization_bps / 100.0 << ','
                  << metrics.fragmentation_bps / 100.0 << ','
                  << metrics.reliability_bps / 100.0 << ','
                  << metrics.average_wait_us / 1'000.0 << ','
                  << metrics.average_provider_latency_us << ','
                  << metrics.average_provider_count_x100 / 100.0 << ','
                  << metrics.total_cost_micros << ','
                  << metrics.average_scheduling_latency_ns << ','
                  << metrics.throughput_jobs_per_second << '\n';
    }
}
