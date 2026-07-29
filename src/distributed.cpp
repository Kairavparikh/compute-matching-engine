#include "cme/distributed.hpp"

#include "cme/hash.hpp"

#include <algorithm>

namespace cme {
namespace {

auto mix(std::uint64_t value) noexcept -> std::uint64_t {
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

}  // namespace

auto SchedulerCluster::add_node(SchedulerNode node) -> bool {
    if (node.id == 0 || node.endpoint.empty() || node.weight == 0) {
        return false;
    }
    std::lock_guard lock(mutex_);
    return nodes_.emplace(node.id, std::move(node)).second;
}

auto SchedulerCluster::remove_node(SchedulerNodeId id) -> bool {
    std::lock_guard lock(mutex_);
    return nodes_.erase(id) != 0;
}

auto SchedulerCluster::heartbeat(SchedulerNodeId id, TimePoint now) -> bool {
    std::lock_guard lock(mutex_);
    const auto it = nodes_.find(id);
    if (it == nodes_.end()) {
        return false;
    }
    it->second.last_heartbeat = now;
    it->second.healthy = true;
    return true;
}

auto SchedulerCluster::expire_nodes(
    TimePoint now,
    std::chrono::milliseconds timeout) -> std::size_t {
    if (timeout.count() <= 0) {
        return 0;
    }
    std::lock_guard lock(mutex_);
    std::size_t expired = 0;
    for (auto& [id, node] : nodes_) {
        (void)id;
        if (node.healthy && now - node.last_heartbeat >= timeout) {
            node.healthy = false;
            ++expired;
        }
    }
    return expired;
}

auto SchedulerCluster::assign(
    std::string_view gpu_type,
    std::string_view region,
    std::size_t replica_count) const -> std::optional<PartitionAssignment> {
    if (replica_count == 0) {
        return std::nullopt;
    }
    std::lock_guard lock(mutex_);
    struct Candidate {
        SchedulerNodeId id;
        unsigned __int128 score;
    };
    std::vector<Candidate> candidates;
    const auto partition_hash = market_hash(gpu_type, region);
    for (const auto& [id, node] : nodes_) {
        if (node.healthy) {
            candidates.push_back({
                id,
                static_cast<unsigned __int128>(mix(partition_hash ^ mix(id))) *
                    node.weight,
            });
        }
    }
    if (candidates.empty()) {
        return std::nullopt;
    }
    std::ranges::sort(candidates, [](const Candidate& left, const Candidate& right) {
        if (left.score != right.score) {
            return left.score > right.score;
        }
        return left.id < right.id;
    });
    const auto count = std::min(replica_count, candidates.size());
    PartitionAssignment assignment{candidates.front().id, {}};
    assignment.replicas.reserve(count - 1);
    for (std::size_t index = 1; index < count; ++index) {
        assignment.replicas.push_back(candidates[index].id);
    }
    return assignment;
}

auto SchedulerCluster::nodes() const -> std::vector<SchedulerNode> {
    std::lock_guard lock(mutex_);
    std::vector<SchedulerNode> result;
    result.reserve(nodes_.size());
    for (const auto& [id, node] : nodes_) {
        (void)id;
        result.push_back(node);
    }
    std::ranges::sort(result, {}, &SchedulerNode::id);
    return result;
}

}  // namespace cme
