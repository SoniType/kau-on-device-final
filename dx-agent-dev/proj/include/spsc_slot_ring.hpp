#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace audio_hid {

template <typename T, std::size_t Capacity>
class SpscSlotRing {
    static_assert(Capacity >= 2, "SPSC ring needs at least two cells");

public:
    SpscSlotRing() = default;
    SpscSlotRing(const SpscSlotRing&) = delete;
    SpscSlotRing& operator=(const SpscSlotRing&) = delete;

    bool try_push(const T& value) {
        const std::size_t write = write_.load(std::memory_order_relaxed);
        const std::size_t next = increment(write);
        if (next == read_.load(std::memory_order_acquire)) {
            return false;
        }
        cells_[write] = value;
        write_.store(next, std::memory_order_release);
        update_max_depth();
        return true;
    }

    bool try_pop(T& value) {
        const std::size_t read = read_.load(std::memory_order_relaxed);
        if (read == write_.load(std::memory_order_acquire)) {
            return false;
        }
        value = cells_[read];
        read_.store(increment(read), std::memory_order_release);
        return true;
    }

    std::size_t size() const {
        const std::size_t write = write_.load(std::memory_order_acquire);
        const std::size_t read = read_.load(std::memory_order_acquire);
        return write >= read ? write - read : Capacity - read + write;
    }

    std::size_t max_depth() const {
        return max_depth_.load(std::memory_order_relaxed);
    }

    constexpr std::size_t capacity() const { return Capacity - 1; }

private:
    static constexpr std::size_t increment(std::size_t value) {
        return (value + 1U) % Capacity;
    }

    void update_max_depth() {
        const std::size_t depth = size();
        std::size_t observed = max_depth_.load(std::memory_order_relaxed);
        while (depth > observed &&
               !max_depth_.compare_exchange_weak(
                   observed, depth, std::memory_order_relaxed)) {
        }
    }

    std::array<T, Capacity> cells_{};
    alignas(64) std::atomic<std::size_t> write_{0};
    alignas(64) std::atomic<std::size_t> read_{0};
    std::atomic<std::size_t> max_depth_{0};
};

}  // namespace audio_hid
