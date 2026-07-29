#include "cme/engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <random>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct Options {
    std::uint64_t providers{1'000};
    std::uint64_t jobs{100'000};
    std::uint32_t threads{1};
    std::uint64_t seed{42};
    bool csv{false};
    bool csv_header{false};
};

auto usage() -> int {
    std::cerr
        << "Usage: cme_benchmark [providers jobs] [options]\n"
        << "  --providers N  Provider count\n"
        << "  --jobs N       Job count\n"
        << "  --threads N    Concurrent submitters (default: 1)\n"
        << "  --seed N       Workload seed (default: 42)\n"
        << "  --csv          Emit one CSV data row\n"
        << "  --csv-header   Emit CSV header before the row\n";
    return 2;
}

auto parse_u64(const char* text, std::uint64_t& value) -> bool {
    char* end = nullptr;
    const auto parsed = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        return false;
    }
    value = parsed;
    return true;
}

auto parse_options(int argc, char** argv, Options& options) -> bool {
    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--csv") {
            options.csv = true;
        } else if (arg == "--csv-header") {
            options.csv = true;
            options.csv_header = true;
        } else if (arg == "--providers" || arg == "--jobs" ||
                   arg == "--threads" || arg == "--seed") {
            if (++i >= argc) {
                return false;
            }
            std::uint64_t value{};
            if (!parse_u64(argv[i], value)) {
                return false;
            }
            if (arg == "--providers") {
                options.providers = value;
            } else if (arg == "--jobs") {
                options.jobs = value;
            } else if (arg == "--threads") {
                if (value > std::numeric_limits<std::uint32_t>::max()) {
                    return false;
                }
                options.threads = static_cast<std::uint32_t>(value);
            } else {
                options.seed = value;
            }
        } else if (!arg.empty() && arg.front() != '-') {
            std::uint64_t value{};
            if (!parse_u64(argv[i], value)) {
                return false;
            }
            if (positional == 0) {
                options.providers = value;
            } else if (positional == 1) {
                options.jobs = value;
            } else {
                return false;
            }
            ++positional;
        } else {
            return false;
        }
    }
    return options.providers >= 6 && options.jobs != 0 && options.threads != 0 &&
           options.threads <= options.jobs;
}

auto percentile(std::vector<std::uint64_t> values, double p) -> std::uint64_t {
    const auto index = static_cast<std::size_t>(
        p * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(index),
                     values.end());
    return values[index];
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parse_options(argc, argv, options)) {
        return usage();
    }

    cme::MatchingEngine engine;
    const auto capacity_per_provider = static_cast<cme::Quantity>(
        std::min<std::uint64_t>(
            std::numeric_limits<cme::Quantity>::max(),
            32 + (options.jobs * 16 / options.providers)));
    for (std::uint64_t i = 1; i <= options.providers; ++i) {
        if (!engine.add_provider({
                .id = i,
                .gpu_type = i % 3 == 0 ? "A100" : "H100",
                .region = i % 2 == 0 ? "us-east" : "us-west",
                .quantity = capacity_per_provider,
                .price_per_gpu_hour = 2'000'000 + (i % 1'000) * 1'000,
            })) {
            std::cerr << "Failed to add provider " << i << '\n';
            return 1;
        }
    }

    std::mt19937_64 random(options.seed);
    std::uniform_int_distribution<std::uint32_t> quantities(1, 16);
    std::vector<cme::Job> jobs;
    jobs.reserve(options.jobs);
    for (std::uint64_t i = 1; i <= options.jobs; ++i) {
        jobs.push_back({
            .id = i,
            .gpu_type = i % 3 == 0 ? "A100" : "H100",
            .region = i % 2 == 0 ? "us-east" : "us-west",
            .quantity = quantities(random),
            .max_price_per_gpu_hour = 3'000'000,
            .duration = std::chrono::hours(1),
            .allow_split = true,
        });
    }

    std::vector<std::uint64_t> latencies(options.jobs);
    std::atomic<std::uint64_t> accepted{};
    std::atomic<std::uint32_t> ready{};
    std::atomic<bool> go{};
    std::vector<std::jthread> workers;
    workers.reserve(options.threads);
    const auto simulated_now = cme::TimePoint{};

    for (std::uint32_t thread_id = 0; thread_id < options.threads; ++thread_id) {
        workers.emplace_back([&, thread_id] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            std::uint64_t local_accepted = 0;
            for (std::uint64_t i = thread_id; i < options.jobs; i += options.threads) {
                const auto start = cme::Clock::now();
                const auto result = engine.submit_job(jobs[i], simulated_now);
                const auto end = cme::Clock::now();
                latencies[i] = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(end - start)
                        .count());
                local_accepted += result.accepted() ? 1U : 0U;
            }
            accepted.fetch_add(local_accepted, std::memory_order_relaxed);
        });
    }

    while (ready.load(std::memory_order_acquire) != options.threads) {
        std::this_thread::yield();
    }
    const auto benchmark_start = cme::Clock::now();
    go.store(true, std::memory_order_release);
    workers.clear();
    const auto elapsed = cme::Clock::now() - benchmark_start;
    const auto seconds = std::chrono::duration<double>(elapsed).count();
    const auto throughput = static_cast<double>(options.jobs) / seconds;
    const auto p50 = percentile(latencies, 0.50) / 1'000.0;
    const auto p95 = percentile(latencies, 0.95) / 1'000.0;
    const auto p99 = percentile(latencies, 0.99) / 1'000.0;

    if (options.csv) {
        if (options.csv_header) {
            std::cout << "providers,jobs,threads,accepted,throughput_jobs_sec,"
                         "p50_us,p95_us,p99_us,seed\n";
        }
        std::cout << options.providers << ',' << options.jobs << ','
                  << options.threads << ',' << accepted.load() << ','
                  << std::fixed << std::setprecision(2) << throughput << ','
                  << p50 << ',' << p95 << ',' << p99 << ',' << options.seed << '\n';
    } else {
        std::cout << std::fixed << std::setprecision(2)
                  << "providers=" << options.providers
                  << " jobs=" << options.jobs
                  << " threads=" << options.threads
                  << " accepted=" << accepted.load()
                  << " throughput_jobs_sec=" << throughput
                  << " p50_us=" << p50
                  << " p95_us=" << p95
                  << " p99_us=" << p99
                  << '\n';
    }
    return accepted.load() == options.jobs ? 0 : 1;
}
