#pragma once

#include "pipeline_types.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace audio_hid {

class AsyncInference {
public:
    using CompletionHandler = std::function<bool(std::uint16_t)>;

    AsyncInference(
        const std::string& model_path,
        int buffer_count,
        PipelineCounters& counters,
        CompletionHandler completion_handler);
    ~AsyncInference();

    AsyncInference(const AsyncInference&) = delete;
    AsyncInference& operator=(const AsyncInference&) = delete;

    int submit(InferenceSlot& slot);
    bool wait_for_idle(std::chrono::milliseconds timeout);

    double latency_mean_us() const;
    double npu_time_mean_us() const;
    double queue_wait_mean_us() const;
    bool callback_error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace audio_hid
