#include "cme/csv.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage: cme_cli <workload.csv> [--quiet]\n";
        return 2;
    }

    std::ifstream input(argv[1]);
    if (!input) {
        std::cerr << "Unable to open workload: " << argv[1] << '\n';
        return 2;
    }

    cme::MatchingEngine engine;
    const bool quiet = argc == 3 && std::string(argv[2]) == "--quiet";
    const auto stats = cme::replay_csv(input, engine, quiet ? nullptr : &std::cout);
    const auto seconds = std::chrono::duration<double>(stats.elapsed).count();
    const auto throughput = seconds == 0.0 ? 0.0 : static_cast<double>(stats.lines) / seconds;

    std::cout << std::fixed << std::setprecision(2)
              << "lines=" << stats.lines
              << " accepted=" << stats.accepted
              << " rejected=" << stats.rejected
              << " errors=" << stats.errors
              << " providers=" << engine.provider_count()
              << " active_reservations=" << engine.reservation_count()
              << " elapsed_ms=" << seconds * 1'000.0
              << " throughput_ops_sec=" << throughput << '\n';
    return stats.errors == 0 ? 0 : 1;
}
