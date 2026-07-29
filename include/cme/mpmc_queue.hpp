#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace cme {

template <typename T>
class BoundedMpmcQueue {
public:
    explicit BoundedMpmcQueue(std::size_t capacity)
        : capacity_(std::bit_ceil(capacity)),
          mask_(capacity_ - 1),
          cells_(std::make_unique<Cell[]>(capacity_)) {
        if (capacity < 2) {
            throw std::invalid_argument("queue capacity must be at least two");
        }
        for (std::size_t index = 0; index < capacity_; ++index) {
            cells_[index].sequence.store(index, std::memory_order_relaxed);
        }
    }

    BoundedMpmcQueue(const BoundedMpmcQueue&) = delete;
    auto operator=(const BoundedMpmcQueue&) -> BoundedMpmcQueue& = delete;

    [[nodiscard]] auto try_push(T value) -> bool {
        auto position = enqueue_position_.load(std::memory_order_relaxed);
        Cell* cell = nullptr;
        for (;;) {
            cell = &cells_[position & mask_];
            const auto sequence = cell->sequence.load(std::memory_order_acquire);
            const auto difference =
                static_cast<std::intptr_t>(sequence) -
                static_cast<std::intptr_t>(position);
            if (difference == 0) {
                if (enqueue_position_.compare_exchange_weak(
                        position, position + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (difference < 0) {
                return false;
            } else {
                position = enqueue_position_.load(std::memory_order_relaxed);
            }
        }
        cell->value.emplace(std::move(value));
        cell->sequence.store(position + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] auto try_pop(T& output) -> bool {
        auto position = dequeue_position_.load(std::memory_order_relaxed);
        Cell* cell = nullptr;
        for (;;) {
            cell = &cells_[position & mask_];
            const auto sequence = cell->sequence.load(std::memory_order_acquire);
            const auto difference =
                static_cast<std::intptr_t>(sequence) -
                static_cast<std::intptr_t>(position + 1);
            if (difference == 0) {
                if (dequeue_position_.compare_exchange_weak(
                        position, position + 1, std::memory_order_relaxed)) {
                    break;
                }
            } else if (difference < 0) {
                return false;
            } else {
                position = dequeue_position_.load(std::memory_order_relaxed);
            }
        }
        output = std::move(*cell->value);
        cell->value.reset();
        cell->sequence.store(position + capacity_, std::memory_order_release);
        return true;
    }

    [[nodiscard]] auto capacity() const noexcept -> std::size_t {
        return capacity_;
    }

private:
    struct Cell {
        std::atomic<std::size_t> sequence{};
        std::optional<T> value;
    };

    const std::size_t capacity_;
    const std::size_t mask_;
    std::unique_ptr<Cell[]> cells_;
    alignas(64) std::atomic<std::size_t> enqueue_position_{};
    alignas(64) std::atomic<std::size_t> dequeue_position_{};
};

}  // namespace cme
