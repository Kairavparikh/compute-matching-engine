#include "cme/live_data.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cme {
namespace {

using Digest = std::array<std::uint8_t, 32>;

constexpr std::array<std::uint32_t, 64> sha256_constants{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

auto sha256(std::string_view input) -> Digest {
    std::array<std::uint32_t, 8> state{
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };
    std::vector<std::uint8_t> data(input.begin(), input.end());
    const auto bit_length = static_cast<std::uint64_t>(data.size()) * 8U;
    data.push_back(0x80U);
    while (data.size() % 64U != 56U) {
        data.push_back(0);
    }
    for (int shift = 56; shift >= 0; shift -= 8) {
        data.push_back(static_cast<std::uint8_t>(bit_length >> shift));
    }

    for (std::size_t block = 0; block < data.size(); block += 64) {
        std::array<std::uint32_t, 64> schedule{};
        for (std::size_t index = 0; index < 16; ++index) {
            const auto offset = block + index * 4;
            schedule[index] =
                (static_cast<std::uint32_t>(data[offset]) << 24U) |
                (static_cast<std::uint32_t>(data[offset + 1]) << 16U) |
                (static_cast<std::uint32_t>(data[offset + 2]) << 8U) |
                static_cast<std::uint32_t>(data[offset + 3]);
        }
        for (std::size_t index = 16; index < schedule.size(); ++index) {
            const auto s0 =
                std::rotr(schedule[index - 15], 7) ^
                std::rotr(schedule[index - 15], 18) ^
                (schedule[index - 15] >> 3U);
            const auto s1 =
                std::rotr(schedule[index - 2], 17) ^
                std::rotr(schedule[index - 2], 19) ^
                (schedule[index - 2] >> 10U);
            schedule[index] =
                schedule[index - 16] + s0 + schedule[index - 7] + s1;
        }

        auto a = state[0];
        auto b = state[1];
        auto c = state[2];
        auto d = state[3];
        auto e = state[4];
        auto f = state[5];
        auto g = state[6];
        auto h = state[7];
        for (std::size_t index = 0; index < schedule.size(); ++index) {
            const auto sum1 =
                std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
            const auto choice = (e & f) ^ (~e & g);
            const auto temporary1 =
                h + sum1 + choice + sha256_constants[index] + schedule[index];
            const auto sum0 =
                std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
            const auto majority = (a & b) ^ (a & c) ^ (b & c);
            const auto temporary2 = sum0 + majority;
            h = g;
            g = f;
            f = e;
            e = d + temporary1;
            d = c;
            c = b;
            b = a;
            a = temporary1 + temporary2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }

    Digest result{};
    for (std::size_t index = 0; index < state.size(); ++index) {
        result[index * 4] = static_cast<std::uint8_t>(state[index] >> 24U);
        result[index * 4 + 1] = static_cast<std::uint8_t>(state[index] >> 16U);
        result[index * 4 + 2] = static_cast<std::uint8_t>(state[index] >> 8U);
        result[index * 4 + 3] = static_cast<std::uint8_t>(state[index]);
    }
    return result;
}

auto digest_hex(const Digest& digest) -> std::string {
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (const auto byte : digest) {
        output << std::setw(2) << static_cast<unsigned>(byte);
    }
    return output.str();
}

auto secure_equal(std::string_view left, std::string_view right) -> bool {
    std::size_t difference = left.size() ^ right.size();
    const auto length = std::min(left.size(), right.size());
    for (std::size_t index = 0; index < length; ++index) {
        difference |= static_cast<unsigned char>(left[index]) ^
                      static_cast<unsigned char>(right[index]);
    }
    return difference == 0;
}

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

using Header = std::unordered_map<std::string, std::size_t>;

auto make_header(const std::string& line) -> Header {
    Header result;
    const auto fields = split_csv(line);
    for (std::size_t index = 0; index < fields.size(); ++index) {
        if (fields[index].empty() || !result.emplace(fields[index], index).second) {
            throw std::runtime_error("duplicate or empty CSV header");
        }
    }
    return result;
}

auto column(const Header& header, std::string_view name) -> std::size_t {
    const auto found = header.find(std::string(name));
    if (found == header.end()) {
        throw std::runtime_error("missing required CSV column: " + std::string(name));
    }
    return found->second;
}

auto value(
    const std::vector<std::string>& fields,
    std::size_t index,
    std::size_t line) -> const std::string& {
    if (index >= fields.size()) {
        throw std::runtime_error("too few CSV fields at line " + std::to_string(line));
    }
    return fields[index];
}

template <typename Integer>
auto integer(std::string_view text, std::string_view name, std::size_t line)
    -> Integer {
    Integer result{};
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), result);
    if (error != std::errc{} || end != text.data() + text.size()) {
        throw std::runtime_error(
            "invalid " + std::string(name) + " at line " + std::to_string(line));
    }
    return result;
}

auto boolean(std::string_view text, std::string_view name, std::size_t line)
    -> bool {
    if (text == "1" || text == "true") {
        return true;
    }
    if (text == "0" || text == "false") {
        return false;
    }
    throw std::runtime_error(
        "invalid " + std::string(name) + " at line " + std::to_string(line));
}

auto stable_id(std::string_view value) -> std::uint64_t {
    std::uint64_t hash = 14'695'981'039'346'656'037ULL;
    for (const auto character : value) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 1'099'511'628'211ULL;
    }
    return hash == 0 ? 1 : hash;
}

auto read_all(std::istream& input, std::size_t maximum_bytes) -> std::string {
    std::string result;
    std::array<char, 8'192> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count <= 0) {
            break;
        }
        const auto amount = static_cast<std::size_t>(count);
        if (result.size() > maximum_bytes ||
            amount > maximum_bytes - result.size()) {
            throw std::runtime_error("authenticated inventory exceeds size limit");
        }
        result.append(buffer.data(), amount);
    }
    return result;
}

auto metadata_value(std::string_view line, std::string_view key)
    -> std::string {
    const std::string prefix = std::string(key) + '=';
    if (!line.starts_with(prefix)) {
        throw std::runtime_error("expected inventory metadata field: " + std::string(key));
    }
    return std::string(line.substr(prefix.size()));
}

}  // namespace

auto hmac_sha256_hex(std::string_view key, std::string_view message)
    -> std::string {
    constexpr std::size_t block_size = 64;
    std::array<std::uint8_t, block_size> normalized_key{};
    if (key.size() > block_size) {
        const auto hashed = sha256(key);
        std::ranges::copy(hashed, normalized_key.begin());
    } else {
        std::ranges::copy(key, normalized_key.begin());
    }
    std::string inner(block_size, '\0');
    std::string outer(block_size, '\0');
    for (std::size_t index = 0; index < block_size; ++index) {
        inner[index] = static_cast<char>(normalized_key[index] ^ 0x36U);
        outer[index] = static_cast<char>(normalized_key[index] ^ 0x5cU);
    }
    inner.append(message);
    const auto inner_hash = sha256(inner);
    outer.append(
        reinterpret_cast<const char*>(inner_hash.data()),
        inner_hash.size());
    return digest_hex(sha256(outer));
}

auto InventoryReplayGuard::accept(
    std::string_view issuer,
    std::string_view nonce) -> bool {
    const std::lock_guard lock(mutex_);
    return seen_.insert(std::string(issuer) + '\0' + std::string(nonce)).second;
}

auto InventoryReplayGuard::size() const -> std::size_t {
    const std::lock_guard lock(mutex_);
    return seen_.size();
}

auto load_authenticated_inventory(
    std::istream& input,
    std::string_view shared_secret,
    const InventoryVerificationOptions& options,
    InventoryReplayGuard* replay_guard) -> InventorySnapshot {
    if (shared_secret.size() < 16) {
        throw std::invalid_argument(
            "inventory shared secret must contain at least 16 bytes");
    }
    if (options.maximum_document_bytes == 0) {
        throw std::invalid_argument("inventory size limit must be positive");
    }
    if (options.now_ms < 0 || options.allowed_clock_skew.count() < 0 ||
        options.maximum_lifetime.count() <= 0) {
        throw std::invalid_argument("inventory verification windows are invalid");
    }
    const auto document = read_all(input, options.maximum_document_bytes);
    std::istringstream lines(document);
    std::string version;
    std::string issuer_line;
    std::string key_id_line;
    std::string issued_line;
    std::string expires_line;
    std::string nonce_line;
    std::string signature_line;
    std::string blank;
    if (!std::getline(lines, version) ||
        !std::getline(lines, issuer_line) ||
        !std::getline(lines, key_id_line) ||
        !std::getline(lines, issued_line) ||
        !std::getline(lines, expires_line) ||
        !std::getline(lines, nonce_line) ||
        !std::getline(lines, signature_line) ||
        !std::getline(lines, blank)) {
        throw std::runtime_error("incomplete authenticated inventory envelope");
    }
    if (version != "CME-INVENTORY-V1" || !blank.empty()) {
        throw std::runtime_error("invalid authenticated inventory envelope");
    }
    InventorySnapshot snapshot{
        .issuer = metadata_value(issuer_line, "issuer"),
        .key_id = metadata_value(key_id_line, "key_id"),
        .nonce = metadata_value(nonce_line, "nonce"),
        .issued_at_ms = integer<UnixMillis>(
            metadata_value(issued_line, "issued_at_ms"), "issued_at_ms", 4),
        .expires_at_ms = integer<UnixMillis>(
            metadata_value(expires_line, "expires_at_ms"), "expires_at_ms", 5),
    };
    const auto signature = metadata_value(signature_line, "signature");
    if (snapshot.issuer.empty() || snapshot.issuer.size() > 128 ||
        snapshot.issuer.find_first_of(",\r\n") != std::string::npos ||
        snapshot.key_id.empty() || snapshot.key_id.size() > 128 ||
        snapshot.key_id.find_first_of(",\r\n") != std::string::npos ||
        snapshot.nonce.size() < 16 || snapshot.nonce.size() > 128 ||
        snapshot.nonce.find_first_of(",\r\n") != std::string::npos ||
        signature.size() != 64) {
        throw std::runtime_error("invalid inventory identity, nonce, or signature");
    }
    if (!options.expected_issuer.empty() &&
        snapshot.issuer != options.expected_issuer) {
        throw std::runtime_error("inventory issuer does not match expected issuer");
    }
    if (!options.expected_key_id.empty() &&
        snapshot.key_id != options.expected_key_id) {
        throw std::runtime_error("inventory key ID does not match expected key");
    }
    if (snapshot.issued_at_ms < 0 ||
        snapshot.expires_at_ms <= snapshot.issued_at_ms ||
        static_cast<std::uint64_t>(snapshot.expires_at_ms) -
                static_cast<std::uint64_t>(snapshot.issued_at_ms) >
            static_cast<std::uint64_t>(options.maximum_lifetime.count())) {
        throw std::runtime_error("inventory snapshot lifetime is invalid");
    }
    const auto skew =
        static_cast<std::uint64_t>(options.allowed_clock_skew.count());
    const auto issued_too_far_in_future =
        snapshot.issued_at_ms > options.now_ms &&
        static_cast<std::uint64_t>(snapshot.issued_at_ms) -
                static_cast<std::uint64_t>(options.now_ms) >
            skew;
    const auto expired_too_long_ago =
        snapshot.expires_at_ms < options.now_ms &&
        static_cast<std::uint64_t>(options.now_ms) -
                static_cast<std::uint64_t>(snapshot.expires_at_ms) >
            skew;
    if (issued_too_far_in_future || expired_too_long_ago) {
        throw std::runtime_error("inventory snapshot is stale or from the future");
    }

    const auto body_offset = static_cast<std::size_t>(lines.tellg());
    const auto body = body_offset <= document.size()
        ? std::string_view(document).substr(body_offset)
        : std::string_view{};
    const auto canonical =
        version + '\n' + issuer_line + '\n' + key_id_line + '\n' +
        issued_line + '\n' + expires_line + '\n' + nonce_line + "\n\n" +
        std::string(body);
    const auto expected_signature = hmac_sha256_hex(shared_secret, canonical);
    if (!secure_equal(signature, expected_signature)) {
        throw std::runtime_error("inventory signature verification failed");
    }

    std::istringstream csv{std::string(body)};
    std::string line;
    if (!std::getline(csv, line)) {
        throw std::runtime_error("authenticated inventory has no CSV body");
    }
    const auto header = make_header(line);
    const auto resource_id = column(header, "resource_id");
    const auto gpu_type = column(header, "gpu_type");
    const auto quantity = column(header, "quantity");
    const auto region = column(header, "region");
    const auto price = column(header, "price_micros");
    const auto latency = column(header, "latency_us");
    const auto reliability = column(header, "reliability_bps");
    const auto nvlink = column(header, "nvlink");
    const auto infiniband = column(header, "infiniband");
    const auto rack = column(header, "rack");
    const auto fault_domain = column(header, "fault_domain");

    std::unordered_set<ProviderId> ids;
    std::size_t line_number = 1;
    while (std::getline(csv, line)) {
        ++line_number;
        if (line.empty()) {
            continue;
        }
        const auto fields = split_csv(line);
        const auto& resource = value(fields, resource_id, line_number);
        const auto provider_id = stable_id(snapshot.issuer + "/" + resource);
        Provider provider{
            .id = provider_id,
            .gpu_type = value(fields, gpu_type, line_number),
            .region = value(fields, region, line_number),
            .quantity = integer<Quantity>(
                value(fields, quantity, line_number), "quantity", line_number),
            .price_per_gpu_hour = integer<PriceMicros>(
                value(fields, price, line_number), "price_micros", line_number),
            .supports_nvlink = boolean(
                value(fields, nvlink, line_number), "nvlink", line_number),
            .supports_infiniband = boolean(
                value(fields, infiniband, line_number), "infiniband", line_number),
            .latency_us = integer<std::uint32_t>(
                value(fields, latency, line_number), "latency_us", line_number),
            .rack = value(fields, rack, line_number),
            .fault_domain = value(fields, fault_domain, line_number),
            .reliability_bps = integer<std::uint32_t>(
                value(fields, reliability, line_number),
                "reliability_bps", line_number),
        };
        if (resource.empty() || provider.gpu_type.empty() ||
            provider.region.empty() || provider.quantity == 0 ||
            provider.reliability_bps > 10'000 ||
            !ids.insert(provider.id).second) {
            throw std::runtime_error(
                "invalid or duplicate inventory resource at line " +
                std::to_string(line_number));
        }
        snapshot.providers.push_back(std::move(provider));
    }
    if (snapshot.providers.empty()) {
        throw std::runtime_error("authenticated inventory contains no providers");
    }
    if (replay_guard != nullptr &&
        !replay_guard->accept(snapshot.issuer, snapshot.nonce)) {
        throw std::runtime_error("inventory snapshot replay detected");
    }
    snapshot.signature_verified = true;
    return snapshot;
}

auto load_price_catalog_csv(std::istream& input) -> PriceCatalogSnapshot {
    std::string line;
    if (!std::getline(input, line)) {
        throw std::runtime_error("price catalog CSV is empty");
    }
    const auto header = make_header(line);
    const auto source = column(header, "source");
    const auto sku = column(header, "sku");
    const auto gpu_type = column(header, "gpu_type");
    const auto region = column(header, "region");
    const auto currency = column(header, "currency");
    const auto price = column(header, "price_micros_per_gpu_hour");
    const auto effective = column(header, "effective_at_ms");
    const auto collected = column(header, "collected_at_ms");

    PriceCatalogSnapshot catalog;
    std::unordered_set<std::string> identities;
    std::size_t line_number = 1;
    while (std::getline(input, line)) {
        ++line_number;
        if (line.empty()) {
            continue;
        }
        const auto fields = split_csv(line);
        PriceQuote quote{
            .source = value(fields, source, line_number),
            .sku = value(fields, sku, line_number),
            .gpu_type = value(fields, gpu_type, line_number),
            .region = value(fields, region, line_number),
            .currency = value(fields, currency, line_number),
            .price_per_gpu_hour = integer<PriceMicros>(
                value(fields, price, line_number), "price", line_number),
            .effective_at_ms = integer<UnixMillis>(
                value(fields, effective, line_number), "effective_at_ms", line_number),
            .collected_at_ms = integer<UnixMillis>(
                value(fields, collected, line_number), "collected_at_ms", line_number),
        };
        const auto identity =
            quote.source + '\0' + quote.sku + '\0' + quote.region;
        if (quote.source.empty() || quote.sku.empty() ||
            quote.gpu_type.empty() || quote.region.empty() ||
            quote.currency.size() != 3 || quote.price_per_gpu_hour == 0 ||
            quote.effective_at_ms <= 0 ||
            quote.collected_at_ms < quote.effective_at_ms ||
            !identities.insert(identity).second) {
            throw std::runtime_error(
                "invalid or duplicate price quote at line " +
                std::to_string(line_number));
        }
        catalog.newest_collection_ms = std::max(
            catalog.newest_collection_ms, quote.collected_at_ms);
        catalog.quotes.push_back(std::move(quote));
    }
    if (catalog.quotes.empty()) {
        throw std::runtime_error("price catalog contains no quotes");
    }
    return catalog;
}

auto load_scheduled_workload_csv(std::istream& input)
    -> std::vector<ScheduledJob> {
    std::string line;
    if (!std::getline(input, line)) {
        throw std::runtime_error("scheduled workload CSV is empty");
    }
    const auto header = make_header(line);
    const auto job_id = column(header, "job_id");
    const auto arrival = column(header, "arrival_ms");
    const auto gpu_type = column(header, "gpu_type");
    const auto quantity = column(header, "quantity");
    const auto duration = column(header, "duration_ms");
    const auto region = column(header, "preferred_region");
    const auto max_price = column(header, "max_price_micros");
    const auto allow_split = column(header, "allow_split");
    const auto max_providers = column(header, "max_providers");
    const auto priority = column(header, "priority");
    const auto max_wait = column(header, "max_wait_ms");
    const auto region_fallback = column(header, "allow_region_fallback");
    const auto nvlink = column(header, "require_nvlink");
    const auto infiniband = column(header, "require_infiniband");
    const auto max_latency = column(header, "max_latency_us");
    const auto fault_domains = column(header, "min_fault_domains");

    std::vector<ScheduledJob> workload;
    std::unordered_set<JobId> ids;
    std::size_t line_number = 1;
    while (std::getline(input, line)) {
        ++line_number;
        if (line.empty()) {
            continue;
        }
        const auto fields = split_csv(line);
        const auto gpu_field = value(fields, gpu_type, line_number);
        std::vector<std::string> acceptable_types;
        std::size_t start = 0;
        while (start < gpu_field.size()) {
            const auto separator = gpu_field.find('|', start);
            acceptable_types.emplace_back(
                gpu_field.substr(start, separator - start));
            if (separator == std::string::npos) {
                break;
            }
            start = separator + 1;
        }
        Job job{
            .id = integer<JobId>(
                value(fields, job_id, line_number), "job_id", line_number),
            .gpu_type = acceptable_types.empty() ? "*" : acceptable_types.front(),
            .region = value(fields, region, line_number),
            .quantity = integer<Quantity>(
                value(fields, quantity, line_number), "quantity", line_number),
            .max_price_per_gpu_hour = integer<PriceMicros>(
                value(fields, max_price, line_number),
                "max_price_micros", line_number),
            .duration = std::chrono::milliseconds(integer<std::int64_t>(
                value(fields, duration, line_number), "duration_ms", line_number)),
            .allow_split = boolean(
                value(fields, allow_split, line_number), "allow_split", line_number),
            .allocation_policy = AllocationPolicy::single_then_cheapest,
            .max_providers = integer<std::uint16_t>(
                value(fields, max_providers, line_number),
                "max_providers", line_number),
            .require_nvlink = boolean(
                value(fields, nvlink, line_number), "require_nvlink", line_number),
            .require_infiniband = boolean(
                value(fields, infiniband, line_number),
                "require_infiniband", line_number),
            .max_latency_us = integer<std::uint32_t>(
                value(fields, max_latency, line_number),
                "max_latency_us", line_number),
            .minimum_fault_domains = integer<std::uint16_t>(
                value(fields, fault_domains, line_number),
                "min_fault_domains", line_number),
            .priority = integer<std::uint32_t>(
                value(fields, priority, line_number), "priority", line_number),
        };
        ScheduledJob scheduled{
            .job = std::move(job),
            .arrival = std::chrono::milliseconds(integer<std::int64_t>(
                value(fields, arrival, line_number), "arrival_ms", line_number)),
            .max_wait = std::chrono::milliseconds(integer<std::int64_t>(
                value(fields, max_wait, line_number), "max_wait_ms", line_number)),
            .allow_region_fallback = boolean(
                value(fields, region_fallback, line_number),
                "allow_region_fallback", line_number),
            .acceptable_gpu_types = std::move(acceptable_types),
        };
        if (gpu_field.empty() || scheduled.job.id == 0 ||
            scheduled.job.gpu_type.empty() ||
            scheduled.job.region.empty() || scheduled.job.quantity == 0 ||
            scheduled.job.duration.count() <= 0 ||
            scheduled.arrival.count() < 0 || scheduled.max_wait.count() < 0 ||
            scheduled.job.max_price_per_gpu_hour == 0 ||
            scheduled.job.max_providers == 0 ||
            scheduled.job.minimum_fault_domains == 0 ||
            scheduled.job.minimum_fault_domains >
                scheduled.job.max_providers ||
            scheduled.job.minimum_fault_domains >
                scheduled.job.quantity ||
            !ids.insert(scheduled.job.id).second) {
            throw std::runtime_error(
                "invalid or duplicate scheduled job at line " +
                std::to_string(line_number));
        }
        workload.push_back(std::move(scheduled));
    }
    if (workload.empty()) {
        throw std::runtime_error("scheduled workload contains no jobs");
    }
    return workload;
}

void validate_price_catalog_freshness(
    const PriceCatalogSnapshot& catalog,
    UnixMillis now_ms,
    std::chrono::milliseconds maximum_age,
    std::chrono::milliseconds allowed_clock_skew) {
    if (now_ms < 0 || maximum_age.count() <= 0 ||
        allowed_clock_skew.count() < 0) {
        throw std::invalid_argument("catalog freshness windows must be positive");
    }
    const auto maximum_age_ms =
        static_cast<std::uint64_t>(maximum_age.count());
    const auto skew_ms =
        static_cast<std::uint64_t>(allowed_clock_skew.count());
    for (const auto& quote : catalog.quotes) {
        const auto future =
            quote.collected_at_ms > now_ms &&
            static_cast<std::uint64_t>(quote.collected_at_ms) -
                    static_cast<std::uint64_t>(now_ms) >
                skew_ms;
        const auto stale =
            quote.collected_at_ms < now_ms &&
            static_cast<std::uint64_t>(now_ms) -
                    static_cast<std::uint64_t>(quote.collected_at_ms) >
                maximum_age_ms;
        if (future || stale) {
            throw std::runtime_error("price catalog is stale or from the future");
        }
    }
}

auto apply_price_catalog(
    std::vector<Provider>& providers,
    const PriceCatalogSnapshot& catalog,
    bool overwrite_provider_prices) -> std::size_t {
    std::size_t updated = 0;
    for (auto& provider : providers) {
        if (provider.price_per_gpu_hour != 0 && !overwrite_provider_prices) {
            continue;
        }
        const PriceQuote* selected = nullptr;
        std::string_view selected_source;
        for (const auto& quote : catalog.quotes) {
            if (quote.currency != "USD" ||
                quote.gpu_type != provider.gpu_type ||
                quote.region != provider.region) {
                continue;
            }
            if (!selected_source.empty() && quote.source != selected_source) {
                throw std::runtime_error(
                    "multiple catalog sources match one provider; "
                    "select a single provider-specific catalog");
            }
            selected_source = quote.source;
            if (selected == nullptr ||
                quote.price_per_gpu_hour < selected->price_per_gpu_hour ||
                (quote.price_per_gpu_hour == selected->price_per_gpu_hour &&
                 std::pair{quote.effective_at_ms, quote.collected_at_ms} >
                     std::pair{
                         selected->effective_at_ms,
                         selected->collected_at_ms})) {
                selected = &quote;
            }
        }
        if (selected != nullptr) {
            provider.price_per_gpu_hour = selected->price_per_gpu_hour;
            ++updated;
        }
    }
    return updated;
}

}  // namespace cme
