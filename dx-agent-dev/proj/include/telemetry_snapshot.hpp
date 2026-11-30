#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace audio_hid {

struct ProcessMemory {
    std::uint64_t rss_bytes = 0;
    std::uint64_t peak_rss_bytes = 0;
};

struct SystemMemory {
    std::uint64_t total_bytes = 0;
    std::uint64_t available_bytes = 0;
};

struct CpuTimes {
    std::uint64_t user = 0;
    std::uint64_t nice = 0;
    std::uint64_t system = 0;
    std::uint64_t idle = 0;
    std::uint64_t iowait = 0;
    std::uint64_t irq = 0;
    std::uint64_t softirq = 0;
    std::uint64_t steal = 0;

    std::uint64_t active() const {
        return user + nice + system + irq + softirq + steal;
    }
    std::uint64_t total() const { return active() + idle + iowait; }
};

struct NpuTelemetry {
    bool available = false;
    std::array<double, 3> utilization{{-1.0, -1.0, -1.0}};
    std::array<int, 3> temperature_c{{0, 0, 0}};
    std::array<std::uint32_t, 3> voltage_mv{{0, 0, 0}};
    std::array<std::uint32_t, 3> clock_mhz{{0, 0, 0}};
    std::uint64_t memory_used_bytes = 0;
    std::uint64_t memory_free_bytes = 0;
};

struct PowerTelemetry {
    bool available = false;
    double watts = 0.0;
    std::string source = "unavailable";
};

struct TelemetrySnapshot {
    std::uint64_t monotonic_ms = 0;
    double system_cpu_percent = 0.0;
    double process_cpu_percent = 0.0;
    std::array<std::uint64_t, 4> cpu_frequency_hz{{0, 0, 0, 0}};
    ProcessMemory process_memory;
    SystemMemory system_memory;
    bool cpu_temperature_available = false;
    double cpu_temperature_c = 0.0;
    bool rp1_temperature_available = false;
    double rp1_temperature_c = 0.0;
    NpuTelemetry npu;
    PowerTelemetry power;
};

}  // namespace audio_hid
