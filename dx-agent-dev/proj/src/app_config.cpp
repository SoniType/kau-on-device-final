#include "app_config.hpp"
#include "keyboard_keys.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace audio_hid {
namespace {

const std::array<const char*, kClassCount> kClassNames{{
    "whistle_up",
    "whistle_down",
    "tongue_click2",
    "shh",
    "clap2",
    "speech",
    "background",
}};

std::string directory_name(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

bool absolute_path(const std::string& path) {
    return !path.empty() && path[0] == '/';
}

std::uint8_t key_usage(const std::string& name) {
    return keyboard_usage_from_name(name);
}

KeyStep step_from_fields(
    const nlohmann::json& item, const KeyStep& defaults) {
    KeyStep step = defaults;
    if (item.contains("usage")) {
        step.usage = static_cast<std::uint8_t>(item.at("usage").get<int>());
    } else if (item.contains("key")) {
        step.usage = key_usage(item.at("key").get<std::string>());
    }
    step.modifier = static_cast<std::uint8_t>(
        item.value("modifier", static_cast<int>(defaults.modifier)));
    step.hold_ms = static_cast<std::uint16_t>(
        item.value("hold_ms", static_cast<int>(defaults.hold_ms)));
    step.gap_ms = static_cast<std::uint16_t>(
        item.value("gap_ms", static_cast<int>(defaults.gap_ms)));
    return step;
}

std::vector<KeyStep> steps_from_text(
    const std::string& text, const KeyStep& defaults) {
    std::vector<KeyStep> steps;
    for (unsigned char character : text) {
        KeyStep step = defaults;
        if (character == ' ') {
            step.usage = key_usage("space");
        } else if (character >= 'A' && character <= 'Z') {
            step.modifier = static_cast<std::uint8_t>(step.modifier | 0x02U);
            step.usage = key_usage(
                std::string(1, static_cast<char>(character - 'A' + 'a')));
        } else if (character >= 'a' && character <= 'z') {
            step.usage = key_usage(std::string(1, static_cast<char>(character)));
        } else if (character >= '0' && character <= '9') {
            step.usage = key_usage(std::string(1, static_cast<char>(character)));
        } else {
            const char* name = nullptr;
            switch (character) {
                case '-': name = "minus"; break;
                case '=': name = "equal"; break;
                case ',': name = "comma"; break;
                case '.': name = "period"; break;
                case '/': name = "slash"; break;
                case ';': name = "semicolon"; break;
                case '\'': name = "quote"; break;
                case '`': name = "grave"; break;
                case '[': name = "leftbracket"; break;
                case ']': name = "rightbracket"; break;
                case '\\': name = "backslash"; break;
                default: break;
            }
            if (name == nullptr) {
                throw std::invalid_argument(
                    "macro text contains an unsupported character");
            }
            step.usage = key_usage(name);
        }
        steps.push_back(step);
    }
    return steps;
}

std::vector<KeyStep> parse_key_steps(const nlohmann::json& item) {
    KeyStep defaults;
    defaults.modifier =
        static_cast<std::uint8_t>(item.value("modifier", 0));
    defaults.hold_ms =
        static_cast<std::uint16_t>(item.value("hold_ms", 25));
    defaults.gap_ms =
        static_cast<std::uint16_t>(item.value("gap_ms", 30));
    if (item.contains("text")) {
        return steps_from_text(item.at("text").get<std::string>(), defaults);
    }
    if (item.contains("macro")) {
        const nlohmann::json& macro = item.at("macro");
        if (macro.is_string()) {
            return steps_from_text(macro.get<std::string>(), defaults);
        }
        std::vector<KeyStep> steps;
        for (const nlohmann::json& entry : macro) {
            if (entry.is_string()) {
                KeyStep step = defaults;
                step.usage = key_usage(entry.get<std::string>());
                steps.push_back(step);
            } else {
                steps.push_back(step_from_fields(entry, defaults));
            }
        }
        return steps;
    }
    if (!item.contains("key") && !item.contains("usage")) {
        throw std::invalid_argument(
            "key mapping needs key, usage, macro, or text");
    }
    return std::vector<KeyStep>(1, step_from_fields(item, defaults));
}

const char* need_value(int argc, char** argv, int& index) {
    if (index + 1 >= argc) {
        throw std::invalid_argument(
            std::string("missing value for ") + argv[index]);
    }
    return argv[++index];
}

}  // namespace

AppConfig load_config(const std::string& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot open config: " + path);
    }
    nlohmann::json root;
    input >> root;

    AppConfig config;
    for (int index = 0; index < kCommandClassCount; ++index) {
        KeyStep step;
        step.usage = static_cast<std::uint8_t>(0x04 + index);
        config.key_mappings[static_cast<std::size_t>(index)].steps.push_back(step);
    }

    const auto& model = root.at("model");
    config.model_path = model.at("path").get<std::string>();
    if (!absolute_path(config.model_path)) {
        config.model_path =
            directory_name(path) + "/" + config.model_path;
    }

    const auto& audio = root.at("audio");
    config.alsa_device = audio.value("device", config.alsa_device);
    config.hop_ms = audio.value("hop_ms", config.hop_ms);
    config.prefer_mmap = audio.value("prefer_mmap", config.prefer_mmap);

    const auto& pipeline = root.at("pipeline");
    config.slot_count = pipeline.value("slot_count", config.slot_count);
    config.dxrt_buffer_count =
        pipeline.value("dxrt_buffer_count", config.dxrt_buffer_count);
    config.max_inflight =
        pipeline.value("max_inflight", config.max_inflight);

    const auto& decision = root.at("decision");
    config.decision.consecutive_required =
        decision.value(
            "consecutive_count", config.decision.consecutive_required);
    config.decision.cooldown = std::chrono::milliseconds(
        decision.value(
            "cooldown_ms",
            static_cast<int>(config.decision.cooldown.count())));
    if (decision.contains("thresholds")) {
        const auto& thresholds = decision.at("thresholds");
        for (int index = 0; index < kClassCount; ++index) {
            const char* name = kClassNames[static_cast<std::size_t>(index)];
            if (thresholds.contains(name)) {
                config.decision.thresholds[static_cast<std::size_t>(index)] =
                    thresholds.at(name).get<float>();
            }
        }
    }

    if (root.contains("key_mapping")) {
        const auto& mappings = root.at("key_mapping");
        for (int index = 0; index < kCommandClassCount; ++index) {
            const char* name = kClassNames[static_cast<std::size_t>(index)];
            if (!mappings.contains(name)) {
                continue;
            }
            const auto& item = mappings.at(name);
            KeyMapping& mapping =
                config.key_mappings[static_cast<std::size_t>(index)];
            mapping.steps = parse_key_steps(item);
        }
    }

    const auto& hid = root.at("hid");
    config.hid_enabled = hid.value("enabled", config.hid_enabled);
    config.hid_transport = hid.value("transport", config.hid_transport);
    config.hid_device = hid.value("usb_device", config.hid_device);
    config.network_host = hid.value("network_host", config.network_host);
    config.network_port = hid.value("network_port", config.network_port);
    config.uart.device = hid.value("uart_device", config.uart.device);
    config.uart.baud = hid.value("baud", config.uart.baud);
    config.uart.max_retries =
        hid.value("max_retries", config.uart.max_retries);
    config.uart.ack_timeout = std::chrono::milliseconds(
        hid.value(
            "ack_timeout_ms",
            static_cast<int>(config.uart.ack_timeout.count())));

    const auto& developer = root.at("developer");
    config.developer_mode =
        developer.value("enabled", config.developer_mode);
    config.telemetry_interval_ms =
        developer.value(
            "interval_ms", config.telemetry_interval_ms);
    config.telemetry_jsonl =
        developer.value("jsonl", config.telemetry_jsonl);
    config.trace_jsonl =
        developer.value("trace_jsonl", config.trace_jsonl);
    config.power_sysfs_path =
        developer.value("power_sysfs_path", config.power_sysfs_path);

    validate_config(config);
    return config;
}

void apply_cli_overrides(int argc, char** argv, AppConfig& config) {
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--config") {
            ++index;
        } else if (argument == "--model") {
            config.model_path = need_value(argc, argv, index);
        } else if (argument == "--wav") {
            config.wav_path = need_value(argc, argv, index);
        } else if (argument == "--device") {
            config.alsa_device = need_value(argc, argv, index);
        } else if (argument == "--hop-ms") {
            config.hop_ms = std::atoi(need_value(argc, argv, index));
        } else if (argument == "--consecutive") {
            config.decision.consecutive_required =
                std::atoi(need_value(argc, argv, index));
        } else if (argument == "--cooldown-ms") {
            config.decision.cooldown = std::chrono::milliseconds(
                std::atoi(need_value(argc, argv, index)));
        } else if (argument == "--dev-mode") {
            config.developer_mode = true;
        } else if (argument == "--telemetry-jsonl") {
            config.telemetry_jsonl = need_value(argc, argv, index);
        } else if (argument == "--trace-jsonl") {
            config.trace_jsonl = need_value(argc, argv, index);
        } else if (argument == "--no-hid") {
            config.hid_enabled = false;
        } else if (argument == "--hid-transport") {
            config.hid_transport = need_value(argc, argv, index);
        } else if (argument == "--hid-host") {
            config.hid_transport = "network";
            config.network_host = need_value(argc, argv, index);
        } else if (argument == "--hid-port") {
            config.network_port = std::atoi(need_value(argc, argv, index));
        } else if (argument == "--uart") {
            config.hid_transport = "uart";
            config.uart.device = need_value(argc, argv, index);
        } else if (argument == "--help") {
            print_usage(argv[0]);
            std::exit(0);
        } else {
            throw std::invalid_argument("unknown argument: " + argument);
        }
    }
    validate_config(config);
}

void validate_config(const AppConfig& config) {
    if (config.model_path.empty()) {
        throw std::invalid_argument("model path is empty");
    }
    if (config.hop_ms < 1 || config.hop_ms > 1000) {
        throw std::invalid_argument("hop_ms must be between 1 and 1000");
    }
    if (config.slot_count < 4 || config.slot_count > 64) {
        throw std::invalid_argument("slot_count must be between 4 and 64");
    }
    if (config.dxrt_buffer_count < 1 ||
        config.max_inflight < 1 ||
        config.max_inflight > config.dxrt_buffer_count ||
        config.max_inflight >= config.slot_count) {
        throw std::invalid_argument(
            "inflight/buffer/slot counts are inconsistent");
    }
    if (config.hid_transport != "usb" &&
        config.hid_transport != "uart" &&
        config.hid_transport != "network") {
        throw std::invalid_argument(
            "hid transport must be network, usb, or uart");
    }
    if (config.hid_transport == "network" &&
        (config.network_port <= 0 || config.network_port > 65535)) {
        throw std::invalid_argument("network HID port is invalid");
    }
    if (config.telemetry_interval_ms < 100) {
        throw std::invalid_argument(
            "telemetry interval must be at least 100 ms");
    }
    for (const float threshold : config.decision.thresholds) {
        if (threshold < 0.0F || threshold > 1.0F) {
            throw std::invalid_argument(
                "confidence thresholds must be in [0,1]");
        }
    }
    for (const KeyMapping& mapping : config.key_mappings) {
        if (mapping.steps.empty()) {
            throw std::invalid_argument("HID key mapping is empty");
        }
        for (const KeyStep& step : mapping.steps) {
            if (step.usage == 0U || step.hold_ms == 0U) {
                throw std::invalid_argument("HID key mapping is invalid");
            }
        }
    }
}

void print_usage(const char* program) {
    std::cout
        << "Usage: " << program
        << " [--config FILE] [--model FILE] [--wav FILE]\n"
        << "       [--device ALSA] [--hop-ms N] [--consecutive N]\n"
        << "       [--cooldown-ms N] [--dev-mode]"
           " [--telemetry-jsonl FILE]\n"
        << "       [--trace-jsonl FILE]"
           " [--hid-transport network|uart] [--hid-host IP]\n"
        << "       [--hid-port PORT] [--uart DEVICE] [--no-hid]\n";
}

}  // namespace audio_hid
