#pragma once

#include "hid_output.hpp"
#include "pipeline_types.hpp"

#include <memory>
#include <string>

namespace audio_hid {

class NetworkHidClient : public HidOutput {
public:
    NetworkHidClient(
        std::string host, int port, PipelineCounters& counters);
    ~NetworkHidClient() override;

    NetworkHidClient(const NetworkHidClient&) = delete;
    NetworkHidClient& operator=(const NetworkHidClient&) = delete;

    bool send(const HidCommand& command) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace audio_hid
