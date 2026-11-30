#pragma once

#include "hid_protocol.hpp"

namespace audio_hid {

class HidOutput {
public:
    virtual ~HidOutput() = default;
    virtual bool send(const HidCommand& command) = 0;
};

}  // namespace audio_hid
