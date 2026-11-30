#include "bottleneck_analyzer.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace audio_hid {
namespace {

double realtime_factor(const PipelineHealth& health) {
    return health.target_windows_per_second > 0.0
               ? health.completed_windows_per_second /
                     health.target_windows_per_second
               : 1.0;
}

double severity_from_ratio(double value, double threshold) {
    if (threshold <= 0.0) {
        return 0.0;
    }
    return std::max(0.0, std::min(1.0, value / threshold - 1.0));
}

}  // namespace

BottleneckAnalyzer::BottleneckAnalyzer(BottleneckConfig config)
    : config_(std::move(config)) {
    if (config_.confirmation_intervals < 1) {
        throw std::invalid_argument("confirmation_intervals must be positive");
    }
}

BottleneckResult BottleneckAnalyzer::classify(
    const PipelineHealth& health) const {
    BottleneckResult result;
    result.state = BottleneckState::kHealthy;

    if (health.telemetry_dropped > 0U) {
        result.state = BottleneckState::kTelemetryDrop;
        result.severity = 1.0;
        result.evidence = "telemetry_dropped=" +
                          std::to_string(health.telemetry_dropped);
        return result;
    }

    const auto busy_and_growing = [this](const StageHealth& stage) {
        return stage.busy_ratio >= config_.busy_ratio_threshold &&
               stage.queue_growth >= config_.queue_growth_threshold;
    };

    std::ostringstream evidence;
    if (busy_and_growing(health.preprocess)) {
        result.state = BottleneckState::kPreprocessBound;
        result.severity = severity_from_ratio(
            health.preprocess.busy_ratio, config_.busy_ratio_threshold);
        evidence << "preprocess_busy=" << health.preprocess.busy_ratio
                 << ",queue_growth=" << health.preprocess.queue_growth;
    } else if (busy_and_growing(health.npu_compute)) {
        result.state = BottleneckState::kNpuComputeBound;
        result.severity = severity_from_ratio(
            health.npu_compute.busy_ratio, config_.busy_ratio_threshold);
        evidence << "npu_busy=" << health.npu_compute.busy_ratio
                 << ",queue_growth=" << health.npu_compute.queue_growth;
    } else if (
        health.npu_queue.queue_growth >= config_.queue_growth_threshold &&
        health.npu_queue.queue_wait_ms > health.npu_compute.service_ms) {
        result.state = BottleneckState::kNpuQueueBound;
        result.severity = std::min(
            1.0, health.npu_queue.queue_wait_ms /
                         std::max(1.0, health.npu_compute.service_ms) - 1.0);
        evidence << "npu_queue_wait_ms=" << health.npu_queue.queue_wait_ms
                 << ",npu_service_ms=" << health.npu_compute.service_ms;
    } else if (busy_and_growing(health.hid)) {
        result.state = BottleneckState::kHidIoBound;
        result.severity = severity_from_ratio(
            health.hid.busy_ratio, config_.busy_ratio_threshold);
        evidence << "hid_busy=" << health.hid.busy_ratio
                 << ",queue_growth=" << health.hid.queue_growth;
    } else if (realtime_factor(health) < config_.realtime_factor_threshold) {
        result.state = BottleneckState::kLowThroughput;
        result.severity = std::min(
            1.0, 1.0 - realtime_factor(health) /
                           config_.realtime_factor_threshold);
        evidence << "realtime_factor=" << realtime_factor(health)
                 << ",threshold=" << config_.realtime_factor_threshold;
    }
    result.evidence = evidence.str();
    return result;
}

BottleneckResult BottleneckAnalyzer::update(const PipelineHealth& health) {
    BottleneckResult candidate = classify(health);
    if (candidate.state == BottleneckState::kHealthy) {
        pending_state_ = BottleneckState::kHealthy;
        pending_count_ = 0;
        return candidate;
    }

    if (candidate.state != pending_state_) {
        pending_state_ = candidate.state;
        pending_count_ = 1;
    } else {
        ++pending_count_;
    }

    if (pending_count_ < config_.confirmation_intervals) {
        candidate.state = BottleneckState::kWarmup;
        candidate.severity = 0.0;
        candidate.evidence = "candidate=" +
                             std::string(bottleneck_state_name(pending_state_)) +
                             ",confirmation=" +
                             std::to_string(pending_count_) + "/" +
                             std::to_string(config_.confirmation_intervals);
    }
    return candidate;
}

const char* bottleneck_state_name(BottleneckState state) {
    switch (state) {
        case BottleneckState::kWarmup:
            return "WARMUP";
        case BottleneckState::kHealthy:
            return "HEALTHY";
        case BottleneckState::kLowThroughput:
            return "LOW_THROUGHPUT";
        case BottleneckState::kPreprocessBound:
            return "PREPROCESS_BOUND";
        case BottleneckState::kNpuQueueBound:
            return "NPU_QUEUE_BOUND";
        case BottleneckState::kNpuComputeBound:
            return "NPU_COMPUTE_BOUND";
        case BottleneckState::kHidIoBound:
            return "HID_IO_BOUND";
        case BottleneckState::kTelemetryDrop:
            return "TELEMETRY_DROP";
    }
    return "UNKNOWN";
}

}  // namespace audio_hid
