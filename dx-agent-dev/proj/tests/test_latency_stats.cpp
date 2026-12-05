#include "latency_stats.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

bool approx_equal(double a, double b, double eps = 1e-3) {
    return std::fabs(a - b) <= eps;
}

void test_empty_and_percentiles() {
    audio_hid::StageLatencyRecorder recorder;
    const auto empty = recorder.drain_interval();
    assert(empty.count == 0U);
    assert(empty.total_ns == 0U);
    assert(empty.mean_us == 0.0);
    assert(empty.p95_us == 0.0);

    for (std::uint64_t i = 1U; i <= 100U; ++i) {
        recorder.record(i * 10000ULL);  // 10 us .. 1000 us
    }

    const auto interval = recorder.drain_interval();
    assert(interval.count == 100U);
    assert(interval.total_ns == 5050ULL * 10000ULL);
    assert(approx_equal(interval.min_us, 10.0));
    assert(approx_equal(interval.max_us, 1000.0));
    assert(approx_equal(interval.mean_us, 505.0));
    assert(approx_equal(interval.p50_us, 500.0));
    assert(approx_equal(interval.p95_us, 950.0));
    assert(approx_equal(interval.p99_us, 990.0));

    // Draining again with no new samples returns empty interval, while session preserves totals.
    const auto second = recorder.drain_interval();
    assert(second.count == 0U);

    recorder.record(2000000ULL);  // 2000 us
    const auto third = recorder.drain_interval();
    assert(third.count == 1U);
    assert(approx_equal(third.min_us, 2000.0));
    assert(approx_equal(third.max_us, 2000.0));

    const auto session = recorder.session_summary();
    assert(session.count == 101U);
    assert(approx_equal(session.min_us, 10.0));
    assert(approx_equal(session.max_us, 2000.0));
    assert(session.total_ns == 5050ULL * 10000ULL + 2000000ULL);
}

void test_reservoir_overflow_and_concurrency() {
    audio_hid::StageLatencyRecorder recorder;
    constexpr std::uint64_t kPerThread = 5000U;
    std::thread writer([&recorder] {
        for (std::uint64_t i = 1U; i <= kPerThread; ++i) {
            recorder.record(i * 1000ULL);
        }
    });

    std::uint64_t drained_count = 0;
    std::uint64_t drained_total_ns = 0;
    while (drained_count < kPerThread) {
        const auto s = recorder.drain_interval();
        drained_count += s.count;
        drained_total_ns += s.total_ns;
        std::this_thread::yield();
    }
    writer.join();

    const auto tail = recorder.drain_interval();
    drained_count += tail.count;
    drained_total_ns += tail.total_ns;

    assert(drained_count == kPerThread);
    const std::uint64_t expected_ns = (kPerThread * (kPerThread + 1U) / 2U) * 1000ULL;
    assert(drained_total_ns == expected_ns);

    const auto session = recorder.session_summary();
    assert(session.count == kPerThread);
    assert(session.total_ns == expected_ns);
    assert(approx_equal(session.min_us, 1.0));
    assert(approx_equal(session.max_us, static_cast<double>(kPerThread)));
    assert(session.p50_us <= session.p95_us);
    assert(session.p95_us <= session.p99_us);
    assert(session.p99_us <= session.max_us);
}

void test_clocks_advance() {
    const std::uint64_t t0 = audio_hid::steady_now_ns();
    const std::uint64_t c0 = audio_hid::thread_cpu_now_ns();
    const std::uint64_t p0 = audio_hid::process_cpu_now_ns();
    volatile double acc = 0.0;
    for (int i = 1; i < 200000; ++i) {
        acc += std::sqrt(static_cast<double>(i));
    }
    (void)acc;
    const std::uint64_t t1 = audio_hid::steady_now_ns();
    const std::uint64_t c1 = audio_hid::thread_cpu_now_ns();
    const std::uint64_t p1 = audio_hid::process_cpu_now_ns();
    assert(t1 > t0);
    assert(c1 > c0);
    assert(p1 > p0);
}

void test_window_trace_writer() {
    audio_hid::PipelineCounters counters;
    audio_hid::WindowTraceWriter disabled("", "bounded", 10, "m.dxnn", counters);
    assert(!disabled.enabled());
    disabled.start();
    disabled.push(audio_hid::WindowTraceRecord{});
    disabled.stop();

    const std::string path = "/tmp/test_audio_hid_trace.jsonl";
    {
        audio_hid::WindowTraceWriter writer(
            path, "bounded", 10, "models/resnet18_v1.dxnn", counters);
        assert(writer.enabled());
        writer.start();
        audio_hid::WindowTraceRecord rec;
        rec.sequence = 1U;
        rec.slot_id = 2U;
        rec.predicted_class = 6;
        rec.confidence = 0.95F;
        rec.t_capture_ns = 100000ULL;
        rec.t_pre_enq_ns = 120000ULL;
        rec.t_pre_start_ns = 150000ULL;
        rec.t_pre_end_ns = 550000ULL;
        rec.t_npu_deq_ns = 570000ULL;
        rec.t_npu_sub_ns = 590000ULL;
        rec.t_npu_cb_ns = 1590000ULL;
        rec.t_cb_end_ns = 1600000ULL;
        rec.t_out_start_ns = 1620000ULL;
        rec.t_dec_end_ns = 1630000ULL;
        rec.preprocess_cpu_ns = 380000ULL;
        rec.callback_cpu_ns = 10000ULL;
        writer.push(rec);
        writer.stop();
    }

    std::ifstream input(path);
    assert(static_cast<bool>(input));
    std::string line1;
    std::string line2;
    assert(static_cast<bool>(std::getline(input, line1)));
    assert(static_cast<bool>(std::getline(input, line2)));

    const auto meta = nlohmann::json::parse(line1);
    assert(meta.at("type") == "trace_meta");
    assert(meta.at("hop_ms") == 10);

    const auto row = nlohmann::json::parse(line2);
    assert(row.at("type") == "window");
    assert(row.at("seq") == 1);
    assert(approx_equal(row.at("preprocess_cpu_us").get<double>(), 380.0));
    assert(approx_equal(row.at("preprocess_wall_us").get<double>(), 400.0));
    assert(approx_equal(row.at("preprocess_sched_us").get<double>(), 20.0));
    assert(counters.telemetry_dropped.load() == 0U);
}

}  // namespace

int main() {
    test_empty_and_percentiles();
    test_reservoir_overflow_and_concurrency();
    test_clocks_advance();
    test_window_trace_writer();
    std::cout << "test_latency_stats: PASS\n";
    return 0;
}
