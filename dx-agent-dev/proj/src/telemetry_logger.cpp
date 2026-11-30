#include "telemetry_logger.hpp"

#include "bounded_slot_queue.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>

namespace audio_hid {
namespace {

struct CounterSnapshot {
    std::uint64_t generated = 0;
    std::uint64_t dropped = 0;
    std::uint64_t preprocessed = 0;
    std::uint64_t submitted = 0;
    std::uint64_t completed = 0;
    std::uint64_t decisions = 0;
    std::uint64_t hid_success = 0;
    std::uint64_t preprocess_busy_ns = 0;
    std::uint64_t npu_wait_ns = 0;
    std::uint64_t hid_busy_ns = 0;
};

CounterSnapshot read_counters(const PipelineCounters& counters) {
    CounterSnapshot result;
    result.generated =
        counters.generated_windows.load(std::memory_order_relaxed);
    result.dropped =
        counters.dropped_windows.load(std::memory_order_relaxed);
    result.preprocessed =
        counters.preprocessed_windows.load(std::memory_order_relaxed);
    result.submitted =
        counters.npu_submitted.load(std::memory_order_relaxed);
    result.completed =
        counters.npu_completed.load(std::memory_order_relaxed);
    result.decisions =
        counters.decision_results.load(std::memory_order_relaxed);
    result.hid_success =
        counters.hid_success.load(std::memory_order_relaxed);
    result.preprocess_busy_ns =
        counters.preprocess_busy_ns.load(std::memory_order_relaxed);
    result.npu_wait_ns =
        counters.npu_wait_ns.load(std::memory_order_relaxed);
    result.hid_busy_ns =
        counters.hid_busy_ns.load(std::memory_order_relaxed);
    return result;
}

std::uint64_t delta(std::uint64_t after, std::uint64_t before) {
    return after >= before ? after - before : 0U;
}

}  // namespace

struct TelemetryLogger::Impl {
    int interval_ms;
    int hop_ms;
    std::string jsonl_path;
    std::string pipeline_mode;
    PipelineCounters& counters;
    RuntimeProvider runtime_provider;
    TelemetryCollector collector;
    BottleneckAnalyzer analyzer;
    BoundedSlotQueue<std::string> lines{64U};
    std::atomic<bool> running{false};
    std::thread sampler;
    std::thread writer;
    std::uint64_t sample_count = 0;
    double cpu_sum = 0.0;
    double max_temperature = 0.0;
    std::uint64_t max_rss = 0;

    Impl(
        int value_interval_ms,
        int value_hop_ms,
        std::string value_path,
        std::string value_mode,
        std::string power_path,
        PipelineCounters& value_counters,
        RuntimeProvider provider)
        : interval_ms(value_interval_ms),
          hop_ms(value_hop_ms),
          jsonl_path(std::move(value_path)),
          pipeline_mode(std::move(value_mode)),
          counters(value_counters),
          runtime_provider(std::move(provider)),
          collector(std::move(power_path)),
          analyzer(BottleneckConfig{}) {}

    void emit_sample(
        CounterSnapshot& previous,
        RuntimeView& previous_view,
        std::chrono::steady_clock::time_point& previous_time) {
        const auto now = std::chrono::steady_clock::now();
        const double elapsed_seconds = std::max(
            0.001,
            std::chrono::duration<double>(now - previous_time).count());
            const double elapsed_ns = elapsed_seconds * 1000000000.0;
            const CounterSnapshot current = read_counters(counters);
            const RuntimeView view = runtime_provider();
            const TelemetrySnapshot telemetry = collector.sample();

            PipelineHealth health;
            health.target_windows_per_second = 1000.0 / hop_ms;
            health.completed_windows_per_second =
                delta(current.completed, previous.completed) /
                elapsed_seconds;
            health.preprocess.rate_per_second =
                delta(current.preprocessed, previous.preprocessed) /
                elapsed_seconds;
            health.preprocess.busy_ratio = std::min(
                1.0,
                delta(
                    current.preprocess_busy_ns,
                    previous.preprocess_busy_ns) /
                    elapsed_ns);
            health.preprocess.queue_depth =
                static_cast<double>(view.preprocess_queue_depth);
            health.preprocess.queue_growth =
                static_cast<double>(view.preprocess_queue_depth) -
                static_cast<double>(previous_view.preprocess_queue_depth);
            health.npu_queue.queue_depth =
                static_cast<double>(view.npu_queue_depth);
            health.npu_queue.queue_growth =
                static_cast<double>(view.npu_queue_depth) -
                static_cast<double>(previous_view.npu_queue_depth);
            health.npu_queue.queue_wait_ms =
                view.dxrt_queue_wait_mean_us / 1000.0;
            health.npu_compute.service_ms =
                view.dxrt_npu_mean_us / 1000.0;
            health.npu_compute.busy_ratio = std::min(
                1.0,
                delta(current.npu_wait_ns, previous.npu_wait_ns) /
                    elapsed_ns);
            health.npu_compute.queue_growth =
                health.npu_queue.queue_growth;
            health.hid.busy_ratio = std::min(
                1.0,
                delta(current.hid_busy_ns, previous.hid_busy_ns) /
                    elapsed_ns);
            health.hid.queue_depth =
                static_cast<double>(view.completion_queue_depth);
            health.hid.queue_growth =
                static_cast<double>(view.completion_queue_depth) -
                static_cast<double>(previous_view.completion_queue_depth);
            health.telemetry_dropped =
                counters.telemetry_dropped.load(std::memory_order_relaxed);
            const BottleneckResult bottleneck = analyzer.update(health);

            nlohmann::json json;
            json["type"] = "sample";
            json["monotonic_ms"] = telemetry.monotonic_ms;
            json["mode"] = pipeline_mode;
            json["cpu"] = {
                {"system_percent", telemetry.system_cpu_percent},
                {"process_percent", telemetry.process_cpu_percent},
                {"frequency_hz", telemetry.cpu_frequency_hz}};
            json["memory"] = {
                {"rss_bytes", telemetry.process_memory.rss_bytes},
                {"peak_rss_bytes", telemetry.process_memory.peak_rss_bytes},
                {"system_total_bytes", telemetry.system_memory.total_bytes},
                {"system_available_bytes",
                 telemetry.system_memory.available_bytes}};
            json["thermal"] = {
                {"cpu_available", telemetry.cpu_temperature_available},
                {"cpu_c", telemetry.cpu_temperature_c},
                {"rp1_available", telemetry.rp1_temperature_available},
                {"rp1_c", telemetry.rp1_temperature_c}};
            json["npu"] = {
                {"available", telemetry.npu.available},
                {"utilization", telemetry.npu.utilization},
                {"temperature_c", telemetry.npu.temperature_c},
                {"voltage_mv", telemetry.npu.voltage_mv},
                {"clock_mhz", telemetry.npu.clock_mhz},
                {"memory_used_bytes", telemetry.npu.memory_used_bytes},
                {"memory_free_bytes", telemetry.npu.memory_free_bytes},
                {"latency_mean_us", view.dxrt_latency_mean_us},
                {"inference_mean_us", view.dxrt_npu_mean_us},
                {"queue_wait_mean_us", view.dxrt_queue_wait_mean_us}};
            json["power"] = {
                {"available", telemetry.power.available},
                {"watts", telemetry.power.watts},
                {"source", telemetry.power.source}};
            json["throughput"] = {
                {"target_windows_s", health.target_windows_per_second},
                {"completed_windows_s",
                 health.completed_windows_per_second},
                {"realtime_factor",
                 health.target_windows_per_second > 0.0
                     ? health.completed_windows_per_second /
                           health.target_windows_per_second
                     : 0.0},
                {"generated_total", current.generated},
                {"dropped_total", current.dropped},
                {"submitted_total", current.submitted},
                {"completed_total", current.completed},
                {"decisions_total", current.decisions},
                {"hid_success_total", current.hid_success}};
            json["queues"] = {
                {"preprocess", view.preprocess_queue_depth},
                {"npu", view.npu_queue_depth},
                {"completion", view.completion_queue_depth}};
            json["bottleneck"] = {
                {"state", bottleneck_state_name(bottleneck.state)},
                {"severity", bottleneck.severity},
                {"evidence", bottleneck.evidence}};

            if (!lines.try_push(json.dump())) {
                counters.telemetry_dropped.fetch_add(
                    1U, std::memory_order_relaxed);
            }
            std::cout << std::fixed << std::setprecision(1)
                      << "[DEV] mode=" << pipeline_mode
                      << " rate=" << health.completed_windows_per_second
                      << "/" << health.target_windows_per_second
                      << " CPU=" << telemetry.process_cpu_percent << "%"
                      << " RSS="
                      << telemetry.process_memory.rss_bytes / (1024U * 1024U)
                      << "MiB NPU="
                      << telemetry.npu.utilization[0] << "/"
                      << telemetry.npu.utilization[1] << "/"
                      << telemetry.npu.utilization[2] << "%"
                      << " temp=" << telemetry.cpu_temperature_c << "C"
                      << " bottleneck="
                      << bottleneck_state_name(bottleneck.state) << "\n";

            previous = current;
            previous_view = view;
            previous_time = now;
    }

    void sample_loop() {
        CounterSnapshot previous = read_counters(counters);
        RuntimeView previous_view = runtime_provider();
        auto previous_time = std::chrono::steady_clock::now();
        auto next_sample = previous_time;

        while (running.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const auto now = std::chrono::steady_clock::now();
            if (now >= next_sample) {
                emit_sample(previous, previous_view, previous_time);
                next_sample = now + std::chrono::milliseconds(interval_ms);
            }
        }
        emit_sample(previous, previous_view, previous_time);
        lines.close();
    }

    void writer_loop() {
        std::ofstream output(jsonl_path, std::ios::out | std::ios::trunc);
        std::string line;
        while (lines.wait_pop(line, std::chrono::milliseconds(100))) {
            output << line << '\n';
            try {
                const nlohmann::json json = nlohmann::json::parse(line);
                ++sample_count;
                cpu_sum += json["cpu"]["process_percent"].get<double>();
                max_rss = std::max(
                    max_rss,
                    json["memory"]["rss_bytes"].get<std::uint64_t>());
                max_temperature = std::max(
                    max_temperature,
                    json["thermal"]["cpu_c"].get<double>());
            } catch (...) {
                counters.telemetry_dropped.fetch_add(
                    1U, std::memory_order_relaxed);
            }
        }
        nlohmann::json summary;
        summary["type"] = "summary";
        summary["samples"] = sample_count;
        summary["process_cpu_mean_percent"] =
            sample_count > 0U ? cpu_sum / sample_count : 0.0;
        summary["rss_peak_bytes"] = max_rss;
        summary["cpu_temperature_peak_c"] = max_temperature;
        summary["telemetry_dropped"] =
            counters.telemetry_dropped.load(std::memory_order_relaxed);
        output << summary.dump() << '\n';
    }
};

TelemetryLogger::TelemetryLogger(
    int interval_ms,
    int hop_ms,
    std::string jsonl_path,
    std::string pipeline_mode,
    std::string power_sysfs_path,
    PipelineCounters& counters,
    RuntimeProvider runtime_provider)
    : impl_(new Impl(
          interval_ms,
          hop_ms,
          std::move(jsonl_path),
          std::move(pipeline_mode),
          std::move(power_sysfs_path),
          counters,
          std::move(runtime_provider))) {}

TelemetryLogger::~TelemetryLogger() { stop(); }

void TelemetryLogger::start() {
    bool expected = false;
    if (!impl_->running.compare_exchange_strong(expected, true)) {
        return;
    }
    impl_->writer = std::thread([this] { impl_->writer_loop(); });
    impl_->sampler = std::thread([this] { impl_->sample_loop(); });
}

void TelemetryLogger::stop() {
    const bool was_running =
        impl_->running.exchange(false, std::memory_order_relaxed);
    if (!was_running) {
        return;
    }
    if (impl_->sampler.joinable()) {
        impl_->sampler.join();
    }
    if (impl_->writer.joinable()) {
        impl_->writer.join();
    }
}

}  // namespace audio_hid
