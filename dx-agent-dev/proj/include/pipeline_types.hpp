#pragma once

#include "feature_extractor.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace audio_hid {

constexpr std::size_t kDefaultSlotCount = 8U;
using SteadyTime = std::chrono::steady_clock::time_point;

struct alignas(64) InferenceSlot {
    std::uint16_t slot_id = 0;
    std::uint64_t sequence = 0;
    SteadyTime captured_at{};
    SteadyTime preprocess_enqueued_at{};
    SteadyTime preprocess_started_at{};
    SteadyTime preprocess_finished_at{};
    SteadyTime npu_dequeued_at{};
    SteadyTime npu_submitted_at{};
    SteadyTime npu_callback_at{};
    SteadyTime npu_completed_at{};
    SteadyTime output_started_at{};
    SteadyTime decision_finished_at{};
    std::uint64_t preprocess_cpu_ns = 0;
    std::uint64_t callback_cpu_ns = 0;
    std::array<float, FeatureExtractor::kAudioSamples> pcm{};
    alignas(64)
        std::array<std::uint8_t, FeatureExtractor::kTensorBytes> tensor{};
    std::array<float, 7> logits{};
    int predicted_class = -1;
    float confidence = 0.0F;
};

struct PipelineCounters {
    std::atomic<std::uint64_t> audio_periods{0};
    std::atomic<std::uint64_t> generated_windows{0};
    std::atomic<std::uint64_t> dropped_windows{0};
    std::atomic<std::uint64_t> preprocessed_windows{0};
    std::atomic<std::uint64_t> npu_submitted{0};
    std::atomic<std::uint64_t> npu_completed{0};
    std::atomic<std::uint64_t> decision_results{0};
    std::atomic<std::uint64_t> hid_success{0};
    std::atomic<std::uint64_t> hid_retries{0};
    std::atomic<std::uint64_t> hid_failures{0};
    std::atomic<std::uint64_t> alsa_xruns{0};
    std::atomic<std::uint64_t> telemetry_dropped{0};
    std::atomic<std::uint64_t> preprocess_busy_ns{0};
    std::atomic<std::uint64_t> npu_wait_ns{0};
    std::atomic<std::uint64_t> hid_busy_ns{0};
    std::atomic<std::uint64_t> inflight_current{0};
    std::atomic<std::uint64_t> inflight_max{0};
};

inline std::uint64_t duration_ns(SteadyTime begin, SteadyTime end) {
    if (end <= begin) {
        return 0U;
    }
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
            .count());
}

inline void update_atomic_max(
    std::atomic<std::uint64_t>& target, std::uint64_t value) {
    std::uint64_t observed = target.load(std::memory_order_relaxed);
    while (value > observed &&
           !target.compare_exchange_weak(
               observed, value, std::memory_order_relaxed)) {
    }
}

}  // namespace audio_hid
