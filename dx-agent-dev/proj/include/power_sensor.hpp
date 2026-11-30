#pragma once

#include "telemetry_snapshot.hpp"

#include <string>

namespace audio_hid {

class PowerSensor {
public:
    explicit PowerSensor(std::string preferred_sysfs_path = "");

    PowerTelemetry sample() const;
    const std::string& source_path() const { return source_path_; }

private:
    static std::string auto_detect();
    std::string source_path_;
};

}  // namespace audio_hid
