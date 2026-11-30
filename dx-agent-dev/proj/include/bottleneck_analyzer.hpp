#pragma once

#include <cstdint>
#include <string>

namespace audio_hid {

enum class BottleneckState {
    kWarmup,
    kHealthy,
    kLowThroughput,
    kPreprocessBound,
    kNpuQueueBound,
    kNpuComputeBound,
    kHidIoBound,
    kTelemetryDrop,
};

struct StageHealth {
    double service_ms = 0.0;
    double queue_wait_ms = 0.0;
    double busy_ratio = 0.0;
    double queue_depth = 0.0;
    double queue_growth = 0.0;
    double rate_per_second = 0.0;
};

struct PipelineHealth {
    double target_windows_per_second = 0.0;
    double completed_windows_per_second = 0.0;
    StageHealth capture;
    StageHealth preprocess;
    StageHealth npu_queue;
    StageHealth npu_compute;
    StageHealth hid;
    std::uint64_t telemetry_dropped = 0;
};

struct BottleneckConfig {
    int confirmation_intervals = 3;
    double busy_ratio_threshold = 0.80;
    double realtime_factor_threshold = 0.90;
    double queue_growth_threshold = 0.5;
};

struct BottleneckResult {
    BottleneckState state = BottleneckState::kWarmup;
    double severity = 0.0;
    std::string evidence;
};

class BottleneckAnalyzer {
public:
    explicit BottleneckAnalyzer(BottleneckConfig config);
    BottleneckResult update(const PipelineHealth& health);

private:
    BottleneckResult classify(const PipelineHealth& health) const;

    BottleneckConfig config_;
    BottleneckState pending_state_ = BottleneckState::kHealthy;
    int pending_count_ = 0;
};

const char* bottleneck_state_name(BottleneckState state);

}  // namespace audio_hid
