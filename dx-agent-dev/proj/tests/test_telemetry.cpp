#include "telemetry_collector.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

int main() {
    const std::string proc_stat_a =
        "cpu  100 10 50 840 0 0 0 0 0 0\n"
        "cpu0 25 2 12 210 0 0 0 0 0 0\n";
    const std::string proc_stat_b =
        "cpu  140 10 70 880 0 0 0 0 0 0\n"
        "cpu0 35 2 17 220 0 0 0 0 0 0\n";
    const auto cpu_a = audio_hid::parse_proc_stat(proc_stat_a);
    const auto cpu_b = audio_hid::parse_proc_stat(proc_stat_b);
    const double usage = audio_hid::cpu_usage_percent(cpu_a.total, cpu_b.total);
    assert(std::fabs(usage - 60.0) < 0.001);

    assert(std::fabs(audio_hid::process_cpu_percent(50000000ULL, 100000000ULL) - 50.0) < 0.001);
    assert(audio_hid::process_cpu_percent(50000000ULL, 0ULL) == 0.0);

    audio_hid::TelemetryCollector collector;
    volatile double burn = 0.0;
    for (int i = 1; i < 400000; ++i) {
        burn += std::sqrt(static_cast<double>(i));
    }
    (void)burn;
    const auto first_sample = collector.sample();
    assert(first_sample.process_cpu_percent > 0.0);

    const std::string status =
        "Name:\trecognize\n"
        "VmRSS:\t   12345 kB\n"
        "VmHWM:\t   15000 kB\n";
    const auto memory = audio_hid::parse_process_status(status);
    assert(memory.rss_bytes == 12345ULL * 1024ULL);
    assert(memory.peak_rss_bytes == 15000ULL * 1024ULL);

    const std::string meminfo =
        "MemTotal:        8000000 kB\n"
        "MemAvailable:    6000000 kB\n";
    const auto system_memory = audio_hid::parse_meminfo(meminfo);
    assert(system_memory.total_bytes == 8000000ULL * 1024ULL);
    assert(system_memory.available_bytes == 6000000ULL * 1024ULL);

    std::cout << "test_telemetry: PASS\n";
    return 0;
}
