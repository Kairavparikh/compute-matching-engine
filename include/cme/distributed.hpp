#pragma once

#include "cme/types.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cme {

using SchedulerNodeId = std::uint64_t;

struct SchedulerNode {
    SchedulerNodeId id{};
    std::string endpoint;
    std::uint32_t weight{1};
    TimePoint last_heartbeat{};
    bool healthy{true};
};

struct PartitionAssignment {
    SchedulerNodeId primary{};
    std::vector<SchedulerNodeId> replicas;

    auto operator==(const PartitionAssignment&) const -> bool = default;
};

class SchedulerCluster {
public:
    [[nodiscard]] auto add_node(SchedulerNode node) -> bool;
    [[nodiscard]] auto remove_node(SchedulerNodeId id) -> bool;
    [[nodiscard]] auto heartbeat(SchedulerNodeId id, TimePoint now) -> bool;
    [[nodiscard]] auto expire_nodes(TimePoint now, std::chrono::milliseconds timeout)
        -> std::size_t;

    [[nodiscard]] auto assign(
        std::string_view gpu_type,
        std::string_view region,
        std::size_t replica_count = 2) const -> std::optional<PartitionAssignment>;
    [[nodiscard]] auto nodes() const -> std::vector<SchedulerNode>;

private:
    mutable std::mutex mutex_;
    std::unordered_map<SchedulerNodeId, SchedulerNode> nodes_;
};

}  // namespace cme
