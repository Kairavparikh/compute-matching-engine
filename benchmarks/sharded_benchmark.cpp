#include "cme/concurrent_engine.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
    const auto jobs = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 100'000;
    const auto threads = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 8;
    const auto shards = argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 16;
    if (jobs == 0 || threads == 0 || shards == 0 || threads > jobs) {
        std::cerr << "Usage: cme_sharded_benchmark [jobs] [threads] [shards]\n";
        return 2;
    }

    constexpr const char* gpu_types[] = {"H100", "A100", "B200", "L40S"};
    constexpr const char* regions[] = {"us-east", "us-west", "eu-west", "ap-south"};
    cme::ShardedMatchingEngine engine(shards);
    std::uint64_t provider_id = 1;
    for (const auto* gpu : gpu_types) {
        for (const auto* region : regions) {
            for (std::size_t index = 0; index < 8; ++index) {
                if (!engine.add_provider({
                        provider_id++, gpu, region,
                        static_cast<cme::Quantity>(jobs / 4 + 1'000),
                        2'000'000 + index * 10'000,
                    })) {
                    return 1;
                }
            }
        }
    }

    std::atomic<std::uint64_t> accepted{};
    std::atomic<std::uint64_t> ready{};
    std::atomic<bool> go{};
    std::vector<std::jthread> workers;
    const auto now = cme::TimePoint{};
    for (std::uint64_t thread_id = 0; thread_id < threads; ++thread_id) {
        workers.emplace_back([&, thread_id] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            std::uint64_t local = 0;
            for (std::uint64_t index = thread_id; index < jobs; index += threads) {
                const auto market = index % 16;
                local += engine.submit_job({
                    .id = index + 1,
                    .gpu_type = gpu_types[market / 4],
                    .region = regions[market % 4],
                    .quantity = 1,
                    .max_price_per_gpu_hour = 3'000'000,
                    .duration = std::chrono::hours(1),
                    .allow_split = true,
                }, now).accepted();
            }
            accepted.fetch_add(local, std::memory_order_relaxed);
        });
    }
    while (ready.load(std::memory_order_acquire) != threads) {
        std::this_thread::yield();
    }
    const auto start = cme::Clock::now();
    go.store(true, std::memory_order_release);
    workers.clear();
    const auto seconds = std::chrono::duration<double>(
        cme::Clock::now() - start).count();
    std::cout << std::fixed << std::setprecision(2)
              << "jobs=" << jobs
              << " threads=" << threads
              << " shards=" << shards
              << " accepted=" << accepted.load()
              << " throughput_jobs_sec="
              << static_cast<double>(jobs) / seconds << '\n';
    return accepted == jobs ? 0 : 1;
}
