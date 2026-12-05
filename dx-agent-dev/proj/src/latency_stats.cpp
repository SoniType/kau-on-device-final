#include "latency_stats.hpp"

#include <nlohmann/json.hpp>

#include <time.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <utility>

namespace audio_hid {
namespace {

double ns_to_us(std::uint64_t ns) { return static_cast<double>(ns) / 1000.0; }

std::uint64_t clock_ns(clockid_t clock_id) {
    struct timespec ts {};
    if (clock_gettime(clock_id, &ts) != 0 || ts.tv_sec < 0 || ts.tv_nsec < 0) {
        return 0U;
    }
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ULL +
           static_cast<std::uint64_t>(ts.tv_nsec);
}

double nearest_rank_percentile_us(
    const std::vector<std::uint64_t>& sorted_samples, double percentile) {
    if (sorted_samples.empty()) {
        return 0.0;
    }
    const std::size_t n = sorted_samples.size();
    std::size_t rank = static_cast<std::size_t>(
        (percentile / 100.0) * static_cast<double>(n) + 0.999999999);
    if (rank < 1U) {
        rank = 1U;
    }
    if (rank > n) {
        rank = n;
    }
    return ns_to_us(sorted_samples[rank - 1U]);
}

}  // namespace

std::uint64_t steady_now_ns() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    if (now.count() <= 0) {
        return 0U;
    }
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

std::uint64_t thread_cpu_now_ns() { return clock_ns(CLOCK_THREAD_CPUTIME_ID); }

std::uint64_t process_cpu_now_ns() { return clock_ns(CLOCK_PROCESS_CPUTIME_ID); }

const char* latency_stage_name(LatencyStage stage) {
    switch (stage) {
        case LatencyStage::kCaptureCopy:
            return "capture_copy";
        case LatencyStage::kCaptureQueueWait:
            return "capture_queue_wait";
        case LatencyStage::kPreprocessWall:
            return "preprocess_wall";
        case LatencyStage::kPreprocessCpu:
            return "preprocess_cpu";
        case LatencyStage::kPreprocessSchedWait:
            return "preprocess_sched";
        case LatencyStage::kNpuQueueWait:
            return "npu_queue_wait";
        case LatencyStage::kNpuThrottleWait:
            return "npu_throttle_wait";
        case LatencyStage::kNpuRoundtripWall:
            return "npu_roundtrip";
        case LatencyStage::kCallbackCpu:
            return "callback_cpu";
        case LatencyStage::kCompletionWait:
            return "completion_wait";
        case LatencyStage::kDecisionCpu:
            return "decision_cpu";
        case LatencyStage::kHidIo:
            return "hid_io";
        case LatencyStage::kE2eDecision:
            return "e2e_decision";
        case LatencyStage::kCount:
            return "unknown";
    }
    return "unknown";
}

StageLatencyRecorder::StageLatencyRecorder() {
    active_samples_.reserve(kMaxIntervalSamples);
    scratch_samples_.reserve(kMaxIntervalSamples);
    session_samples_.reserve(kMaxSessionSamples);
}

std::uint64_t StageLatencyRecorder::next_rand(std::uint64_t& state) {
    state ^= state >> 12U;
    state ^= state << 25U;
    state ^= state >> 27U;
    return state * 2685821657736338717ULL;
}

void StageLatencyRecorder::record(std::uint64_t duration_ns) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (interval_count_ == 0U) {
        interval_min_ns_ = duration_ns;
        interval_max_ns_ = duration_ns;
    } else {
        interval_min_ns_ = std::min(interval_min_ns_, duration_ns);
        interval_max_ns_ = std::max(interval_max_ns_, duration_ns);
    }
    ++interval_count_;
    interval_total_ns_ += duration_ns;

    if (active_samples_.size() < kMaxIntervalSamples) {
        active_samples_.push_back(duration_ns);
    } else {
        const std::size_t idx =
            static_cast<std::size_t>(next_rand(rng_state_) % interval_count_);
        if (idx < kMaxIntervalSamples) {
            active_samples_[idx] = duration_ns;
        }
    }

    if (session_count_ == 0U) {
        session_min_ns_ = duration_ns;
        session_max_ns_ = duration_ns;
    } else {
        session_min_ns_ = std::min(session_min_ns_, duration_ns);
        session_max_ns_ = std::max(session_max_ns_, duration_ns);
    }
    ++session_count_;
    session_total_ns_ += duration_ns;

    if (session_samples_.size() < kMaxSessionSamples) {
        session_samples_.push_back(duration_ns);
    } else {
        const std::size_t idx =
            static_cast<std::size_t>(next_rand(rng_state_) % session_count_);
        if (idx < kMaxSessionSamples) {
            session_samples_[idx] = duration_ns;
        }
    }
}

LatencySummary StageLatencyRecorder::compute_summary(
    std::uint64_t count,
    std::uint64_t total_ns,
    std::uint64_t min_ns,
    std::uint64_t max_ns,
    std::vector<std::uint64_t>& samples) {
    LatencySummary summary;
    if (count == 0U) {
        samples.clear();
        return summary;
    }
    summary.count = count;
    summary.total_ns = total_ns;
    summary.mean_us =
        (static_cast<double>(total_ns) / static_cast<double>(count)) / 1000.0;
    summary.min_us = ns_to_us(min_ns);
    summary.max_us = ns_to_us(max_ns);
    if (!samples.empty()) {
        std::sort(samples.begin(), samples.end());
        summary.p50_us = nearest_rank_percentile_us(samples, 50.0);
        summary.p95_us = nearest_rank_percentile_us(samples, 95.0);
        summary.p99_us = nearest_rank_percentile_us(samples, 99.0);
    }
    samples.clear();
    return summary;
}

LatencySummary StageLatencyRecorder::drain_interval() {
    std::uint64_t count = 0;
    std::uint64_t total_ns = 0;
    std::uint64_t min_ns = 0;
    std::uint64_t max_ns = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        count = interval_count_;
        total_ns = interval_total_ns_;
        min_ns = interval_min_ns_;
        max_ns = interval_max_ns_;
        scratch_samples_.clear();
        active_samples_.swap(scratch_samples_);
        interval_count_ = 0;
        interval_total_ns_ = 0;
        interval_min_ns_ = 0;
        interval_max_ns_ = 0;
    }
    return compute_summary(count, total_ns, min_ns, max_ns, scratch_samples_);
}

LatencySummary StageLatencyRecorder::session_summary() const {
    std::uint64_t count = 0;
    std::uint64_t total_ns = 0;
    std::uint64_t min_ns = 0;
    std::uint64_t max_ns = 0;
    std::vector<std::uint64_t> local_samples;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        count = session_count_;
        total_ns = session_total_ns_;
        min_ns = session_min_ns_;
        max_ns = session_max_ns_;
        local_samples = session_samples_;
    }
    return compute_summary(count, total_ns, min_ns, max_ns, local_samples);
}

void PipelineLatencyTracker::record(
    LatencyStage stage, std::uint64_t duration_ns) {
    const std::size_t index = static_cast<std::size_t>(stage);
    if (index < kLatencyStageCount) {
        recorders_[index].record(duration_ns);
    }
}

PipelineLatencyTracker::StageSummaryArray
PipelineLatencyTracker::drain_interval() {
    StageSummaryArray result{};
    for (std::size_t i = 0; i < kLatencyStageCount; ++i) {
        result[i] = recorders_[i].drain_interval();
    }
    return result;
}

PipelineLatencyTracker::StageSummaryArray
PipelineLatencyTracker::session_summary() const {
    StageSummaryArray result{};
    for (std::size_t i = 0; i < kLatencyStageCount; ++i) {
        result[i] = recorders_[i].session_summary();
    }
    return result;
}

WindowTraceWriter::WindowTraceWriter(
    std::string path,
    std::string mode,
    int hop_ms,
    std::string model_path,
    PipelineCounters& counters)
    : path_(std::move(path)),
      mode_(std::move(mode)),
      hop_ms_(hop_ms),
      model_path_(std::move(model_path)),
      counters_(counters) {}

WindowTraceWriter::~WindowTraceWriter() { stop(); }

bool WindowTraceWriter::enabled() const { return !path_.empty(); }

void WindowTraceWriter::start() {
    if (!enabled()) {
        return;
    }
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) {
        return;
    }
    writer_ = std::thread([this] { writer_loop(); });
}

void WindowTraceWriter::stop() {
    if (!enabled()) {
        return;
    }
    const bool was_running = running_.exchange(false, std::memory_order_relaxed);
    if (!was_running) {
        return;
    }
    queue_.close();
    if (writer_.joinable()) {
        writer_.join();
    }
}

void WindowTraceWriter::push(const WindowTraceRecord& record) {
    if (!enabled() || !running_.load(std::memory_order_relaxed)) {
        return;
    }
    if (!queue_.try_push(record)) {
        counters_.telemetry_dropped.fetch_add(1U, std::memory_order_relaxed);
    }
}

void WindowTraceWriter::writer_loop() {
    std::ofstream output(path_, std::ios::out | std::ios::trunc);
    if (!output) {
        counters_.telemetry_dropped.fetch_add(1U, std::memory_order_relaxed);
        return;
    }

    nlohmann::json meta;
    meta["type"] = "trace_meta";
    meta["mode"] = mode_;
    meta["hop_ms"] = hop_ms_;
    meta["model"] = model_path_;
    output << meta.dump() << '\n';

    const auto write_record = [&](const WindowTraceRecord& record) {
        const std::uint64_t pre_wall_ns =
            record.t_pre_end_ns >= record.t_pre_start_ns
                ? record.t_pre_end_ns - record.t_pre_start_ns
                : 0U;
        const std::uint64_t pre_sched_ns =
            pre_wall_ns > record.preprocess_cpu_ns
                ? pre_wall_ns - record.preprocess_cpu_ns
                : 0U;

        nlohmann::json row;
        row["type"] = "window";
        row["seq"] = record.sequence;
        row["slot"] = record.slot_id;
        row["class"] = record.predicted_class;
        row["confidence"] = record.confidence;
        row["t_capture_us"] = ns_to_us(record.t_capture_ns);
        row["t_pre_enq_us"] = ns_to_us(record.t_pre_enq_ns);
        row["t_pre_start_us"] = ns_to_us(record.t_pre_start_ns);
        row["t_pre_end_us"] = ns_to_us(record.t_pre_end_ns);
        row["t_npu_deq_us"] = ns_to_us(record.t_npu_deq_ns);
        row["t_npu_sub_us"] = ns_to_us(record.t_npu_sub_ns);
        row["t_npu_cb_us"] = ns_to_us(record.t_npu_cb_ns);
        row["t_cb_end_us"] = ns_to_us(record.t_cb_end_ns);
        row["t_out_start_us"] = ns_to_us(record.t_out_start_ns);
        row["t_dec_end_us"] = ns_to_us(record.t_dec_end_ns);
        row["preprocess_cpu_us"] = ns_to_us(record.preprocess_cpu_ns);
        row["preprocess_wall_us"] = ns_to_us(pre_wall_ns);
        row["preprocess_sched_us"] = ns_to_us(pre_sched_ns);
        row["callback_cpu_us"] = ns_to_us(record.callback_cpu_ns);
        output << row.dump() << '\n';
    };

    WindowTraceRecord record{};
    while (true) {
        if (queue_.wait_pop(record, std::chrono::milliseconds(100))) {
            write_record(record);
        } else if (queue_.closed()) {
            break;
        }
    }
    while (queue_.try_pop(record)) {
        write_record(record);
    }
    output.flush();
}

}  // namespace audio_hid
