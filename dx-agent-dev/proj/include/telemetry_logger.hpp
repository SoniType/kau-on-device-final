#pragma once

#include "bottleneck_analyzer.hpp"
#include "latency_stats.hpp"
#include "pipeline_types.hpp"
#include "telemetry_collector.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace audio_hid {

struct RuntimeView {
    std::size_t preprocess_queue_depth = 0;
    std::size_t npu_queue_depth = 0;
    std::size_t completion_queue_depth = 0;
    double dxrt_latency_mean_us = 0.0;
    double dxrt_npu_mean_us = 0.0;
    double dxrt_queue_wait_mean_us = 0.0;
};

class TelemetryLogger {
public:
    using RuntimeProvider = std::function<RuntimeView()>;

    TelemetryLogger(
        int interval_ms,
        int hop_ms,
        int max_inflight,
        std::string jsonl_path,
        std::string pipeline_mode,
        std::string power_sysfs_path,
        PipelineCounters& counters,
        PipelineLatencyTracker& latency_tracker,
        RuntimeProvider runtime_provider);
    ~TelemetryLogger();

    TelemetryLogger(const TelemetryLogger&) = delete;
    TelemetryLogger& operator=(const TelemetryLogger&) = delete;

    void start();
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace audio_hid
