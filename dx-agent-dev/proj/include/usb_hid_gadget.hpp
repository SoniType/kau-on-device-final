#pragma once

#include "hid_output.hpp"
#include "pipeline_types.hpp"

#include <memory>
#include <string>

namespace audio_hid {

class UsbHidGadget : public HidOutput {
public:
    UsbHidGadget(std::string device, PipelineCounters& counters);
    ~UsbHidGadget() override;

    UsbHidGadget(const UsbHidGadget&) = delete;
    UsbHidGadget& operator=(const UsbHidGadget&) = delete;

    bool send(const HidCommand& command) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace audio_hid
