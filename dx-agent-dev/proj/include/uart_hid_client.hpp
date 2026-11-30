#pragma once

#include "hid_output.hpp"
#include "hid_protocol.hpp"
#include "pipeline_types.hpp"

#include <chrono>
#include <memory>
#include <string>

namespace audio_hid {

struct UartHidConfig {
    std::string device = "/dev/serial0";
    int baud = 115200;
    int max_retries = 3;
    std::chrono::milliseconds ack_timeout{100};
};

class UartHidClient : public HidOutput {
public:
    UartHidClient(UartHidConfig config, PipelineCounters& counters);
    ~UartHidClient() override;

    UartHidClient(const UartHidClient&) = delete;
    UartHidClient& operator=(const UartHidClient&) = delete;

    bool send(const HidCommand& command) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace audio_hid
