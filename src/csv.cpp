#include "cme/csv.hpp"

#include <charconv>
#include <chrono>
#include <sstream>
#include <string_view>
#include <vector>

namespace cme {
namespace {

auto split(std::string& line) -> std::vector<std::string_view> {
    std::vector<std::string_view> fields;
    std::size_t begin = 0;
    while (begin <= line.size()) {
        const auto end = line.find(',', begin);
        fields.emplace_back(line.data() + begin,
                            (end == std::string::npos ? line.size() : end) - begin);
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    return fields;
}

template <typename T>
auto number(std::string_view text, T& value) -> bool {
    const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && ptr == text.data() + text.size();
}

}  // namespace

auto replay_csv(std::istream& input, MatchingEngine& engine, std::ostream* output) -> ReplayStats {
    ReplayStats stats;
    auto simulated_now = TimePoint{};
    std::string line;
    const auto started = Clock::now();

    while (std::getline(input, line)) {
        ++stats.lines;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        auto fields = split(line);
        bool ok = false;

        if ((fields[0] == "ADD" || fields[0] == "UPDATE") && fields.size() == 6) {
            Provider provider;
            ok = number(fields[1], provider.id) &&
                 number(fields[4], provider.quantity) &&
                 number(fields[5], provider.price_per_gpu_hour);
            provider.gpu_type = fields[2];
            provider.region = fields[3];
            if (ok) {
                ok = fields[0] == "ADD"
                    ? engine.add_provider(std::move(provider))
                    : engine.update_provider(std::move(provider));
            }
        } else if (fields[0] == "REMOVE" && fields.size() == 2) {
            ProviderId id{};
            ok = number(fields[1], id) && engine.remove_provider(id);
        } else if (fields[0] == "SUBMIT" && fields.size() == 9) {
            Job job;
            std::uint64_t duration_ms{};
            unsigned split_flag{};
            ok = number(fields[1], job.id) &&
                 number(fields[4], job.quantity) &&
                 number(fields[5], job.max_price_per_gpu_hour) &&
                 number(fields[6], duration_ms) &&
                 number(fields[7], split_flag);
            // The optional ninth field is a stable label for trace generators.
            (void)fields[8];
            job.gpu_type = fields[2];
            job.region = fields[3];
            job.duration = std::chrono::milliseconds(duration_ms);
            job.allow_split = split_flag != 0;
            if (ok) {
                const auto result = engine.submit_job(job, simulated_now);
                result.accepted() ? ++stats.accepted : ++stats.rejected;
                if (output != nullptr) {
                    *output << "job=" << job.id << ",status=" << to_string(result.status)
                            << ",allocations=" << result.allocations.size()
                            << ",cost_micros=" << result.total_cost_micros << '\n';
                }
            }
        } else if (fields[0] == "CANCEL" && fields.size() == 2) {
            JobId id{};
            ok = number(fields[1], id) && engine.cancel_job(id, simulated_now);
        } else if (fields[0] == "ADVANCE" && fields.size() == 2) {
            std::uint64_t milliseconds{};
            ok = number(fields[1], milliseconds);
            if (ok) {
                simulated_now += std::chrono::milliseconds(milliseconds);
                (void)engine.expire_reservations(simulated_now);
            }
        }

        if (!ok) {
            ++stats.errors;
            if (output != nullptr) {
                *output << "line=" << stats.lines << ",status=error\n";
            }
        }
    }
    stats.elapsed = Clock::now() - started;
    return stats;
}

}  // namespace cme
