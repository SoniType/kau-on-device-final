#include "bounded_slot_queue.hpp"
#include "spsc_slot_ring.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <thread>

namespace {

constexpr std::uint32_t kItems = 250000U;

void test_bounded() {
    audio_hid::BoundedSlotQueue<std::uint32_t> queue(64U);
    std::atomic<std::uint64_t> sum{0};
    std::thread producer([&] {
        for (std::uint32_t value = 1; value <= kItems; ++value) {
            while (!queue.wait_push(value, std::chrono::milliseconds(10))) {
            }
        }
        queue.close();
    });
    std::thread consumer([&] {
        std::uint32_t expected = 1;
        std::uint32_t value = 0;
        while (queue.wait_pop(value, std::chrono::milliseconds(10))) {
            assert(value == expected++);
            sum.fetch_add(value, std::memory_order_relaxed);
        }
        assert(expected == kItems + 1U);
    });
    producer.join();
    consumer.join();
    assert(sum.load() ==
           static_cast<std::uint64_t>(kItems) * (kItems + 1U) / 2U);
}

void test_spsc() {
    audio_hid::SpscSlotRing<std::uint32_t, 65> queue;
    std::atomic<std::uint64_t> sum{0};
    std::thread producer([&] {
        for (std::uint32_t value = 1; value <= kItems; ++value) {
            while (!queue.try_push(value)) {
                std::this_thread::yield();
            }
        }
    });
    std::thread consumer([&] {
        for (std::uint32_t expected = 1; expected <= kItems; ++expected) {
            std::uint32_t value = 0;
            while (!queue.try_pop(value)) {
                std::this_thread::yield();
            }
            assert(value == expected);
            sum.fetch_add(value, std::memory_order_relaxed);
        }
    });
    producer.join();
    consumer.join();
    assert(sum.load() ==
           static_cast<std::uint64_t>(kItems) * (kItems + 1U) / 2U);
}

}  // namespace

int main() {
    test_bounded();
    test_spsc();
    std::cout << "test_queue_stress: PASS\n";
    return 0;
}
