#include "usb_hid_gadget.hpp"

#include "pipeline_types.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace audio_hid {
namespace {

bool write_report(int file, const std::uint8_t report[8]) {
    std::size_t offset = 0;
    while (offset < 8U) {
        const ssize_t written =
            ::write(file, report + offset, 8U - offset);
        if (written > 0) {
            offset += static_cast<std::size_t>(written);
        } else if (written < 0 && errno != EINTR && errno != EAGAIN) {
            return false;
        }
    }
    return true;
}

}  // namespace

struct UsbHidGadget::Impl {
    PipelineCounters& counters;
    int file = -1;

    Impl(const std::string& device, PipelineCounters& value_counters)
        : counters(value_counters) {
        file = ::open(device.c_str(), O_RDWR | O_CLOEXEC);
        if (file < 0) {
            throw std::runtime_error(
                "failed to open USB HID gadget " + device + ": " +
                std::strerror(errno) +
                ". The computer connection is the Pico USB-A cable, "
                "not this gadget device.");
        }
    }

    ~Impl() {
        if (file >= 0) {
            const std::uint8_t release[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            write_report(file, release);
            ::close(file);
        }
    }
};

UsbHidGadget::UsbHidGadget(
    std::string device, PipelineCounters& counters)
    : impl_(new Impl(device, counters)) {}

UsbHidGadget::~UsbHidGadget() = default;

bool UsbHidGadget::send(const HidCommand& command) {
    const auto started = std::chrono::steady_clock::now();
    std::uint8_t pressed[8] = {
        command.modifier, 0, command.usage, 0, 0, 0, 0, 0};
    const std::uint8_t release[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    const bool wrote =
        write_report(impl_->file, pressed) &&
        (std::this_thread::sleep_for(std::chrono::milliseconds(command.hold_ms)),
         write_report(impl_->file, release));
    impl_->counters.hid_busy_ns.fetch_add(
        duration_ns(started, std::chrono::steady_clock::now()),
        std::memory_order_relaxed);
    if (!wrote) {
        impl_->counters.hid_failures.fetch_add(
            1U, std::memory_order_relaxed);
        return false;
    }
    impl_->counters.hid_success.fetch_add(1U, std::memory_order_relaxed);
    return true;
}

}  // namespace audio_hid
