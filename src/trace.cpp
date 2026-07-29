#include "cme/trace.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cme {
namespace {

auto split_csv(std::string line) -> std::vector<std::string> {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (true) {
        const auto comma = line.find(',', start);
        fields.emplace_back(line.substr(start, comma - start));
        if (comma == std::string::npos) {
            return fields;
        }
        start = comma + 1;
    }
}

auto header_map(const std::string& line) -> std::unordered_map<std::string, std::size_t> {
    std::unordered_map<std::string, std::size_t> result;
    const auto fields = split_csv(line);
    for (std::size_t index = 0; index < fields.size(); ++index) {
        result.emplace(fields[index], index);
    }
    return result;
}

auto require_column(
    const std::unordered_map<std::string, std::size_t>& header,
    std::string_view name) -> std::size_t {
    const auto found = header.find(std::string(name));
    if (found == header.end()) {
        throw std::runtime_error("trace CSV is missing required column: " + std::string(name));
    }
    return found->second;
}

auto field(
    const std::vector<std::string>& fields,
    std::size_t index,
    std::size_t line) -> const std::string& {
    if (index >= fields.size()) {
        throw std::runtime_error("trace CSV has too few fields at line " + std::to_string(line));
    }
    return fields[index];
}

template <typename Integer>
auto parse_integer(std::string_view value, std::string_view name, std::size_t line)
    -> Integer {
    Integer result{};
    const auto [end, error] =
        std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::runtime_error(
            "invalid " + std::string(name) + " at line " + std::to_string(line));
    }
    return result;
}

auto stable_id(std::string_view value) -> std::uint64_t {
    std::uint64_t hash = 14'695'981'039'346'656'037ULL;
    for (const auto character : value) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 1'099'511'628'211ULL;
    }
    return hash == 0 ? 1 : hash;
}

auto gpu_types(std::string_view value) -> std::vector<std::string> {
    std::vector<std::string> result;
    std::size_t start = 0;
    while (start < value.size()) {
        const auto separator = value.find('|', start);
        result.emplace_back(value.substr(start, separator - start));
        if (separator == std::string_view::npos) {
            break;
        }
        start = separator + 1;
    }
    return result;
}

auto priority_for(std::string_view qos) -> std::uint32_t {
    if (qos == "LS") {
        return 3;
    }
    if (qos == "Burstable") {
        return 2;
    }
    if (qos == "BE") {
        return 1;
    }
    return 0;
}

}  // namespace

auto load_alibaba_gpu_v2023(
    std::istream& nodes,
    std::istream& pods,
    const AlibabaV2023Options& options) -> TraceDataset {
    TraceDataset dataset;
    dataset.metadata = {
        .source = "Alibaba cluster-trace-gpu-v2023",
        .snapshot = "public historical production trace",
        .capacity_unit = "milli_gpu",
        .has_prices = false,
        .has_regions = false,
        .has_latency = false,
        .has_reliability = false,
        .assumptions = {
            "node GPU capacity is scaled to milli-GPU units",
            "missing region uses '" + options.assumed_region + "'",
            "missing price uses the caller-provided assumed price",
            "qos maps to priority: LS=3, Burstable=2, BE=1",
            "arrival is normalized to the earliest creation_time",
        },
    };

    std::string line;
    if (!std::getline(nodes, line)) {
        throw std::runtime_error("Alibaba node CSV is empty");
    }
    const auto node_header = header_map(line);
    const auto node_name = require_column(node_header, "sn");
    const auto node_gpu = require_column(node_header, "gpu");
    const auto node_model = require_column(node_header, "model");
    std::size_t line_number = 1;
    while (std::getline(nodes, line)) {
        ++line_number;
        if (line.empty()) {
            continue;
        }
        const auto fields = split_csv(line);
        const auto count =
            parse_integer<std::uint32_t>(field(fields, node_gpu, line_number), "gpu", line_number);
        const auto& model = field(fields, node_model, line_number);
        if (count == 0 || model.empty() || model == "nan") {
            continue;
        }
        if (count > std::numeric_limits<Quantity>::max() / 1'000U) {
            throw std::runtime_error("GPU capacity overflow at line " + std::to_string(line_number));
        }
        dataset.providers.push_back({
            .id = stable_id(field(fields, node_name, line_number)),
            .gpu_type = model,
            .region = options.assumed_region,
            .quantity = count * 1'000U,
            .price_per_gpu_hour = options.assumed_price_per_gpu_hour / 1'000U,
            .reliability_bps = 10'000,
        });
    }

    if (!std::getline(pods, line)) {
        throw std::runtime_error("Alibaba pod CSV is empty");
    }
    const auto pod_header = header_map(line);
    const auto pod_name = require_column(pod_header, "name");
    const auto pod_num_gpu = require_column(pod_header, "num_gpu");
    const auto pod_gpu_milli = require_column(pod_header, "gpu_milli");
    const auto pod_gpu_spec = require_column(pod_header, "gpu_spec");
    const auto pod_qos = require_column(pod_header, "qos");
    const auto pod_creation = require_column(pod_header, "creation_time");
    const auto pod_deletion = require_column(pod_header, "deletion_time");

    struct RawJob {
        std::string name;
        std::uint32_t num_gpu{};
        std::uint32_t gpu_milli{};
        std::string spec;
        std::string qos;
        std::int64_t creation{};
        std::int64_t deletion{};
    };
    std::vector<RawJob> raw_jobs;
    std::int64_t earliest = std::numeric_limits<std::int64_t>::max();
    line_number = 1;
    while (std::getline(pods, line)) {
        ++line_number;
        if (line.empty()) {
            continue;
        }
        const auto fields = split_csv(line);
        RawJob raw{
            .name = field(fields, pod_name, line_number),
            .num_gpu = parse_integer<std::uint32_t>(
                field(fields, pod_num_gpu, line_number), "num_gpu", line_number),
            .gpu_milli = parse_integer<std::uint32_t>(
                field(fields, pod_gpu_milli, line_number), "gpu_milli", line_number),
            .spec = field(fields, pod_gpu_spec, line_number),
            .qos = field(fields, pod_qos, line_number),
            .creation = parse_integer<std::int64_t>(
                field(fields, pod_creation, line_number), "creation_time", line_number),
            .deletion = parse_integer<std::int64_t>(
                field(fields, pod_deletion, line_number), "deletion_time", line_number),
        };
        if (raw.num_gpu == 0) {
            continue;
        }
        earliest = std::min(earliest, raw.creation);
        raw_jobs.push_back(std::move(raw));
    }

    dataset.workload.reserve(raw_jobs.size());
    for (auto& raw : raw_jobs) {
        const auto quantity = raw.num_gpu == 1
            ? raw.gpu_milli
            : raw.num_gpu * 1'000U;
        const auto duration_seconds = std::max<std::int64_t>(1, raw.deletion - raw.creation);
        auto accepted_types = gpu_types(raw.spec);
        Job job{
            .id = stable_id(raw.name),
            .gpu_type = accepted_types.empty() ? "*" : accepted_types.front(),
            .region = options.assumed_region,
            .quantity = quantity,
            .max_price_per_gpu_hour = std::numeric_limits<PriceMicros>::max(),
            .duration = std::chrono::milliseconds(duration_seconds * 1'000),
            .allow_split = raw.num_gpu > 1,
            .allocation_policy = AllocationPolicy::single_then_cheapest,
            .max_providers = raw.num_gpu > 1
                ? std::numeric_limits<std::uint16_t>::max()
                : static_cast<std::uint16_t>(1),
            .priority = priority_for(raw.qos),
        };
        dataset.workload.push_back({
            .job = std::move(job),
            .arrival = std::chrono::milliseconds((raw.creation - earliest) * 1'000),
            .max_wait = options.max_wait,
            .allow_region_fallback = false,
            .acceptable_gpu_types = std::move(accepted_types),
        });
    }
    return dataset;
}

}  // namespace cme
