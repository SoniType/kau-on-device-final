#pragma once

#include "decision_fsm.hpp"
#include "uart_hid_client.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace audio_hid {

struct KeyStep {
    std::uint8_t modifier = 0;
    std::uint8_t usage = 0;
    std::uint16_t hold_ms = 25;
    std::uint16_t gap_ms = 30;
};

struct KeyMapping {
    std::vector<KeyStep> steps;
};

struct AppConfig {
    std::string model_path;
    std::string wav_path;
    std::string alsa_device = "hw:2,0";
    int hop_ms = 100;
    int slot_count = 8;
    int dxrt_buffer_count = 4;
    int max_inflight = 4;
    bool prefer_mmap = true;
    bool developer_mode = false;
    int telemetry_interval_ms = 1000;
    std::string telemetry_jsonl = "telemetry.jsonl";
    std::string trace_jsonl;
    std::string power_sysfs_path;
    bool hid_enabled = true;
    std::string hid_transport = "network";
    std::string hid_device = "/dev/hidg0";
    std::string network_host = "auto";
    int network_port = 8765;
    UartHidConfig uart;
    DecisionConfig decision;
    std::array<KeyMapping, kCommandClassCount> key_mappings{};
};

AppConfig load_config(const std::string& path);
void apply_cli_overrides(int argc, char** argv, AppConfig& config);
void validate_config(const AppConfig& config);
void print_usage(const char* program);

}  // namespace audio_hid
