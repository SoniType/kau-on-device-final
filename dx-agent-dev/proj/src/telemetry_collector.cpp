#include "telemetry_collector.hpp"
#include "latency_stats.hpp"

#include <dxrt/dxrt_cxx_api.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace audio_hid {
namespace {

CpuTimes parse_cpu_line(const std::string& line) {
    CpuTimes times;
    std::istringstream input(line);
    std::string name;
    input >> name >> times.user >> times.nice >> times.system >> times.idle >>
        times.iowait >> times.irq >> times.softirq >> times.steal;
    return times;
}

std::uint64_t parse_kilobyte_field(
    const std::string& text, const std::string& key) {
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.compare(0, key.size(), key) != 0) {
            continue;
        }
        std::istringstream value(line.substr(key.size()));
        std::uint64_t kilobytes = 0;
        value >> kilobytes;
        return kilobytes * 1024ULL;
    }
    return 0;
}

}  // namespace

ParsedCpuStat parse_proc_stat(const std::string& text) {
    ParsedCpuStat result;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.compare(0, 4, "cpu ") == 0) {
            result.total = parse_cpu_line(line);
        } else if (
            line.size() > 3U && line.compare(0, 3, "cpu") == 0 &&
            line[3] >= '0' && line[3] <= '9') {
            result.cores.push_back(parse_cpu_line(line));
        }
    }
    return result;
}

double cpu_usage_percent(const CpuTimes& before, const CpuTimes& after) {
    const std::uint64_t total_before = before.total();
    const std::uint64_t total_after = after.total();
    const std::uint64_t active_before = before.active();
    const std::uint64_t active_after = after.active();
    if (total_after <= total_before || active_after < active_before) {
        return 0.0;
    }
    return 100.0 * static_cast<double>(active_after - active_before) /
           static_cast<double>(total_after - total_before);
}

double process_cpu_percent(
    std::uint64_t process_cpu_delta_ns, std::uint64_t wall_delta_ns) {
    if (wall_delta_ns == 0U) {
        return 0.0;
    }
    return 100.0 * static_cast<double>(process_cpu_delta_ns) /
           static_cast<double>(wall_delta_ns);
}

ProcessMemory parse_process_status(const std::string& text) {
    ProcessMemory memory;
    memory.rss_bytes = parse_kilobyte_field(text, "VmRSS:");
    memory.peak_rss_bytes = parse_kilobyte_field(text, "VmHWM:");
    return memory;
}

SystemMemory parse_meminfo(const std::string& text) {
    SystemMemory memory;
    memory.total_bytes = parse_kilobyte_field(text, "MemTotal:");
    memory.available_bytes =
        parse_kilobyte_field(text, "MemAvailable:");
    return memory;
}

TelemetryCollector::TelemetryCollector(std::string power_sysfs_path)
    : power_sensor_(std::move(power_sysfs_path)) {
    reset_baseline();
}

void TelemetryCollector::reset_baseline() {
    const ParsedCpuStat cpu = parse_proc_stat(read_text("/proc/stat"));
    previous_cpu_ = cpu.total;
    previous_process_cpu_ns_ = process_cpu_now_ns();
    previous_wall_ns_ = steady_now_ns();
    has_previous_ = true;
}

std::string TelemetryCollector::read_text(const std::string& path) {
    std::ifstream input(path);
    if (!input) {
        return "";
    }
    return std::string(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
}

std::uint64_t TelemetryCollector::read_uint64(const std::string& path) {
    std::ifstream input(path);
    std::uint64_t value = 0;
    input >> value;
    return value;
}

double TelemetryCollector::read_millidegrees(
    const std::string& path, bool& available) {
    std::ifstream input(path);
    double value = 0.0;
    if (!(input >> value)) {
        available = false;
        return 0.0;
    }
    available = true;
    return value / 1000.0;
}

TelemetrySnapshot TelemetryCollector::sample() {
    TelemetrySnapshot snapshot;
    snapshot.monotonic_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());

    const ParsedCpuStat cpu = parse_proc_stat(read_text("/proc/stat"));
    const std::uint64_t current_process_cpu_ns = process_cpu_now_ns();
    const std::uint64_t current_wall_ns = steady_now_ns();
    if (has_previous_) {
        snapshot.system_cpu_percent =
            cpu_usage_percent(previous_cpu_, cpu.total);
        const std::uint64_t process_delta_ns =
            current_process_cpu_ns >= previous_process_cpu_ns_
                ? current_process_cpu_ns - previous_process_cpu_ns_
                : 0U;
        const std::uint64_t wall_delta_ns =
            current_wall_ns >= previous_wall_ns_
                ? current_wall_ns - previous_wall_ns_
                : 0U;
        snapshot.process_cpu_percent =
            process_cpu_percent(process_delta_ns, wall_delta_ns);
    }
    previous_cpu_ = cpu.total;
    previous_process_cpu_ns_ = current_process_cpu_ns;
    previous_wall_ns_ = current_wall_ns;
    has_previous_ = true;

    snapshot.process_memory =
        parse_process_status(read_text("/proc/self/status"));
    snapshot.system_memory = parse_meminfo(read_text("/proc/meminfo"));

    for (std::size_t core = 0; core < snapshot.cpu_frequency_hz.size(); ++core) {
        snapshot.cpu_frequency_hz[core] =
            read_uint64(
                "/sys/devices/system/cpu/cpu" + std::to_string(core) +
                "/cpufreq/scaling_cur_freq") *
            1000ULL;
    }

    snapshot.cpu_temperature_c = read_millidegrees(
        "/sys/class/thermal/thermal_zone0/temp",
        snapshot.cpu_temperature_available);
    snapshot.rp1_temperature_c = read_millidegrees(
        "/sys/class/hwmon/hwmon1/temp1_input",
        snapshot.rp1_temperature_available);

    try {
        if (dxrt::DeviceStatus::GetDeviceCount() > 0) {
            const dxrt::DeviceStatus device =
                dxrt::DeviceStatus::GetCurrentStatus(0);
            snapshot.npu.available = device.IsValid();
            for (int core = 0; core < 3; ++core) {
                snapshot.npu.utilization[static_cast<std::size_t>(core)] =
                    device.GetCoreUtilization(core);
                snapshot.npu.temperature_c[static_cast<std::size_t>(core)] =
                    device.GetTemperature(core);
                snapshot.npu.voltage_mv[static_cast<std::size_t>(core)] =
                    device.GetNpuVoltage(core);
                snapshot.npu.clock_mhz[static_cast<std::size_t>(core)] =
                    device.GetNpuClock(core);
            }
            snapshot.npu.memory_used_bytes = device.GetMemoryUsed();
            snapshot.npu.memory_free_bytes = device.GetMemoryFree();
        }
    } catch (const std::exception&) {
        snapshot.npu.available = false;
    }

    snapshot.power = power_sensor_.sample();
    return snapshot;
}

}  // namespace audio_hid
