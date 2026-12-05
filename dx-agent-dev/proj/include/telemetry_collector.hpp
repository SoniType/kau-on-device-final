#pragma once

#include "power_sensor.hpp"
#include "telemetry_snapshot.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace audio_hid {

struct ParsedCpuStat {
    CpuTimes total;
    std::vector<CpuTimes> cores;
};

ParsedCpuStat parse_proc_stat(const std::string& text);
double cpu_usage_percent(const CpuTimes& before, const CpuTimes& after);
double process_cpu_percent(
    std::uint64_t process_cpu_delta_ns,
    std::uint64_t wall_delta_ns);
ProcessMemory parse_process_status(const std::string& text);
SystemMemory parse_meminfo(const std::string& text);

class TelemetryCollector {
public:
    explicit TelemetryCollector(std::string power_sysfs_path = "");
    void reset_baseline();
    TelemetrySnapshot sample();

private:
    static std::string read_text(const std::string& path);
    static std::uint64_t read_uint64(const std::string& path);
    static double read_millidegrees(const std::string& path, bool& available);

    PowerSensor power_sensor_;
    CpuTimes previous_cpu_{};
    std::uint64_t previous_process_cpu_ns_ = 0;
    std::uint64_t previous_wall_ns_ = 0;
    bool has_previous_ = false;
};

}  // namespace audio_hid
