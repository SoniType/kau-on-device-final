#include "uart_hid_client.hpp"

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace audio_hid {
namespace {

speed_t baud_constant(int baud) {
    if (baud == 115200) {
        return B115200;
    }
    if (baud == 230400) {
        return B230400;
    }
    throw std::invalid_argument("supported UART baud values: 115200, 230400");
}

bool write_all(int file, const std::vector<std::uint8_t>& bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const ssize_t written =
            ::write(file, bytes.data() + offset, bytes.size() - offset);
        if (written > 0) {
            offset += static_cast<std::size_t>(written);
        } else if (written < 0 && errno != EINTR && errno != EAGAIN) {
            return false;
        }
    }
    return true;
}

bool read_ack(
    int file,
    std::chrono::milliseconds timeout,
    HidAck& ack) {
    std::array<std::uint8_t, kHidAckPacketSize> bytes{};
    std::size_t offset = 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (offset < bytes.size()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        const int remaining_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - now)
                .count());
        pollfd descriptor{file, POLLIN, 0};
        const int poll_result = poll(&descriptor, 1, remaining_ms);
        if (poll_result <= 0) {
            return false;
        }
        const ssize_t received =
            ::read(file, bytes.data() + offset, bytes.size() - offset);
        if (received > 0) {
            offset += static_cast<std::size_t>(received);
        } else if (received < 0 && errno != EINTR && errno != EAGAIN) {
            return false;
        }
    }
    return decode_hid_ack(bytes.data(), bytes.size(), ack);
}

}  // namespace

struct UartHidClient::Impl {
    UartHidConfig config;
    PipelineCounters& counters;
    int file = -1;

    Impl(UartHidConfig value, PipelineCounters& value_counters)
        : config(std::move(value)), counters(value_counters) {
        file = ::open(
            config.device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (file < 0) {
            throw std::runtime_error(
                "failed to open UART " + config.device + ": " +
                std::strerror(errno));
        }
        termios settings{};
        if (tcgetattr(file, &settings) != 0) {
            throw std::runtime_error("tcgetattr failed");
        }
        cfmakeraw(&settings);
        const speed_t baud = baud_constant(config.baud);
        cfsetispeed(&settings, baud);
        cfsetospeed(&settings, baud);
        settings.c_cflag |= CLOCAL | CREAD;
        settings.c_cflag &= ~CSTOPB;
        settings.c_cflag &= ~CRTSCTS;
        if (tcsetattr(file, TCSANOW, &settings) != 0) {
            throw std::runtime_error("tcsetattr failed");
        }
        tcflush(file, TCIOFLUSH);
    }

    ~Impl() {
        if (file >= 0) {
            ::close(file);
        }
    }
};

UartHidClient::UartHidClient(
    UartHidConfig config, PipelineCounters& counters)
    : impl_(new Impl(std::move(config), counters)) {}

UartHidClient::~UartHidClient() = default;

bool UartHidClient::send(const HidCommand& command) {
    const auto started = std::chrono::steady_clock::now();
    const std::vector<std::uint8_t> packet = encode_hid_command(command);
    for (int attempt = 0; attempt < impl_->config.max_retries; ++attempt) {
        if (attempt > 0) {
            impl_->counters.hid_retries.fetch_add(
                1U, std::memory_order_relaxed);
        }
        if (!write_all(impl_->file, packet)) {
            continue;
        }
        HidAck ack;
        if (!read_ack(impl_->file, impl_->config.ack_timeout, ack) ||
            ack.sequence != command.sequence) {
            continue;
        }
        if (ack.status == HidAckStatus::kOk ||
            ack.status == HidAckStatus::kDuplicate) {
            impl_->counters.hid_success.fetch_add(
                1U, std::memory_order_relaxed);
            impl_->counters.hid_busy_ns.fetch_add(
                duration_ns(started, std::chrono::steady_clock::now()),
                std::memory_order_relaxed);
            return true;
        }
    }
    impl_->counters.hid_failures.fetch_add(
        1U, std::memory_order_relaxed);
    impl_->counters.hid_busy_ns.fetch_add(
        duration_ns(started, std::chrono::steady_clock::now()),
        std::memory_order_relaxed);
    return false;
}

}  // namespace audio_hid
