#include "power_sensor.hpp"

#include <glob.h>

#include <fstream>
#include <utility>

namespace audio_hid {

PowerSensor::PowerSensor(std::string preferred_sysfs_path)
    : source_path_(
          preferred_sysfs_path.empty()
              ? auto_detect()
              : std::move(preferred_sysfs_path)) {}

std::string PowerSensor::auto_detect() {
    glob_t matches{};
    const int result = glob(
        "/sys/class/hwmon/hwmon*/power*_input", 0, nullptr, &matches);
    std::string path;
    if (result == 0 && matches.gl_pathc > 0U) {
        path = matches.gl_pathv[0];
    }
    globfree(&matches);
    return path;
}

PowerTelemetry PowerSensor::sample() const {
    PowerTelemetry result;
    if (source_path_.empty()) {
        return result;
    }

    std::ifstream input(source_path_);
    double microwatts = 0.0;
    if (!(input >> microwatts) || microwatts < 0.0) {
        return result;
    }

    result.available = true;
    result.watts = microwatts / 1000000.0;
    result.source = source_path_;
    return result;
}

}  // namespace audio_hid
