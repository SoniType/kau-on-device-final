#pragma once

#include "bounded_slot_queue.hpp"
#include "pipeline_types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace audio_hid {

std::uint64_t steady_now_ns();
std::uint64_t thread_cpu_now_ns();
std::uint64_t process_cpu_now_ns();

enum class LatencyStage : std::size_t {
    kCaptureCopy = 0,
    kCaptureQueueWait,
    kPreprocessWall,
    kPreprocessCpu,
    kPreprocessSchedWait,
    kNpuQueueWait,
    kNpuThrottleWait,
    kNpuRoundtripWall,
    kCallbackCpu,
    kCompletionWait,
    kDecisionCpu,
    kHidIo,
    kE2eDecision,
    kCount
};

constexpr std::size_t kLatencyStageCount =
    static_cast<std::size_t>(LatencyStage::kCount);

const char* latency_stage_name(LatencyStage stage);

struct LatencySummary {
    std::uint64_t count = 0;
    std::uint64_t total_ns = 0;
    double mean_us = 0.0;
    double min_us = 0.0;
    double p50_us = 0.0;
    double p95_us = 0.0;
    double p99_us = 0.0;
    double max_us = 0.0;
};

class StageLatencyRecorder {
public:
    static constexpr std::size_t kMaxIntervalSamples = 4096U;
    static constexpr std::size_t kMaxSessionSamples = 8192U;

    StageLatencyRecorder();

    StageLatencyRecorder(const StageLatencyRecorder&) = delete;
    StageLatencyRecorder& operator=(const StageLatencyRecorder&) = delete;

    void record(std::uint64_t duration_ns);
    LatencySummary drain_interval();
    LatencySummary session_summary() const;

private:
    static std::uint64_t next_rand(std::uint64_t& state);
    static LatencySummary compute_summary(
        std::uint64_t count,
        std::uint64_t total_ns,
        std::uint64_t min_ns,
        std::uint64_t max_ns,
        std::vector<std::uint64_t>& samples);

    mutable std::mutex mutex_;
    std::uint64_t rng_state_ = 0x9E3779B97F4A7C15ULL;

    std::uint64_t interval_count_ = 0;
    std::uint64_t interval_total_ns_ = 0;
    std::uint64_t interval_min_ns_ = 0;
    std::uint64_t interval_max_ns_ = 0;
    std::vector<std::uint64_t> active_samples_;
    std::vector<std::uint64_t> scratch_samples_;

    std::uint64_t session_count_ = 0;
    std::uint64_t session_total_ns_ = 0;
    std::uint64_t session_min_ns_ = 0;
    std::uint64_t session_max_ns_ = 0;
    std::vector<std::uint64_t> session_samples_;
};

class PipelineLatencyTracker {
public:
    using StageSummaryArray = std::array<LatencySummary, kLatencyStageCount>;

    void record(LatencyStage stage, std::uint64_t duration_ns);
    StageSummaryArray drain_interval();
    StageSummaryArray session_summary() const;

private:
    std::array<StageLatencyRecorder, kLatencyStageCount> recorders_;
};

struct WindowTraceRecord {
    std::uint64_t sequence = 0;
    std::uint16_t slot_id = 0;
    int predicted_class = -1;
    float confidence = 0.0F;
    std::uint64_t t_capture_ns = 0;
    std::uint64_t t_pre_enq_ns = 0;
    std::uint64_t t_pre_start_ns = 0;
    std::uint64_t t_pre_end_ns = 0;
    std::uint64_t t_npu_deq_ns = 0;
    std::uint64_t t_npu_sub_ns = 0;
    std::uint64_t t_npu_cb_ns = 0;
    std::uint64_t t_cb_end_ns = 0;
    std::uint64_t t_out_start_ns = 0;
    std::uint64_t t_dec_end_ns = 0;
    std::uint64_t preprocess_cpu_ns = 0;
    std::uint64_t callback_cpu_ns = 0;
};

class WindowTraceWriter {
public:
    WindowTraceWriter(
        std::string path,
        std::string mode,
        int hop_ms,
        std::string model_path,
        PipelineCounters& counters);
    ~WindowTraceWriter();

    WindowTraceWriter(const WindowTraceWriter&) = delete;
    WindowTraceWriter& operator=(const WindowTraceWriter&) = delete;

    bool enabled() const;
    void start();
    void stop();
    void push(const WindowTraceRecord& record);

private:
    void writer_loop();

    std::string path_;
    std::string mode_;
    int hop_ms_;
    std::string model_path_;
    PipelineCounters& counters_;
    BoundedSlotQueue<WindowTraceRecord> queue_{4096U};
    std::atomic<bool> running_{false};
    std::thread writer_;
};

}  // namespace audio_hid
