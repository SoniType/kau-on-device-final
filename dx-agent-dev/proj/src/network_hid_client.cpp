#include "network_hid_client.hpp"
#include "keyboard_keys.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace audio_hid {
namespace {

bool wait_fd(int file, short events, int timeout_ms) {
    pollfd descriptor{file, events, 0};
    const int result = poll(&descriptor, 1, timeout_ms);
    return result > 0 && (descriptor.revents & events) != 0;
}

bool write_all(int file, const std::string& bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const ssize_t written = ::send(
            file,
            bytes.data() + offset,
            bytes.size() - offset,
            MSG_NOSIGNAL);
        if (written > 0) {
            offset += static_cast<std::size_t>(written);
        } else if (written < 0 && errno != EINTR && errno != EAGAIN) {
            return false;
        }
    }
    return true;
}

std::string key_name(std::uint8_t usage) {
    return keyboard_name_from_usage(usage);
}

constexpr int kDiscoveryPort = 8766;

bool discover_host(std::string& host, int& port) {
    const int socket_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_fd < 0) {
        return false;
    }
    int enabled = 1;
    setsockopt(
        socket_fd, SOL_SOCKET, SO_BROADCAST, &enabled, sizeof(enabled));
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = 0;
    if (bind(socket_fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        ::close(socket_fd);
        return false;
    }

    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    destination.sin_port = htons(kDiscoveryPort);
    const char probe[] = "AUDIOHID?\n";
    bool found = false;
    for (int attempt = 0; attempt < 3 && !found; ++attempt) {
        sendto(
            socket_fd,
            probe,
            sizeof(probe) - 1,
            0,
            reinterpret_cast<sockaddr*>(&destination),
            sizeof(destination));
        if (!wait_fd(socket_fd, POLLIN, 300)) {
            continue;
        }
        char buffer[64];
        sockaddr_in sender{};
        socklen_t sender_length = sizeof(sender);
        const ssize_t received = recvfrom(
            socket_fd,
            buffer,
            sizeof(buffer) - 1,
            0,
            reinterpret_cast<sockaddr*>(&sender),
            &sender_length);
        if (received < 8 || std::memcmp(buffer, "AUDIOHID ", 9) != 0) {
            continue;
        }
        buffer[received] = '\0';
        const int announced_port = std::atoi(buffer + 9);
        if (announced_port <= 0 || announced_port > 65535) {
            continue;
        }
        char address[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &sender.sin_addr, address, sizeof(address)) ==
            nullptr) {
            continue;
        }
        host = address;
        port = announced_port;
        found = true;
    }
    ::close(socket_fd);
    return found;
}

}  // namespace

struct NetworkHidClient::Impl {
    std::string host;
    int port = 0;
    bool automatic = false;
    PipelineCounters& counters;
    int file = -1;
    bool warned = false;

    Impl(std::string value_host, int value_port, PipelineCounters& value_counters)
        : host(std::move(value_host)),
          port(value_port),
          automatic(host.empty() || host == "auto"),
          counters(value_counters) {}

    ~Impl() { close_file(); }

    void close_file() {
        if (file >= 0) {
            ::close(file);
            file = -1;
        }
    }

    bool connect_once() {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* result = nullptr;
        const std::string port_text = std::to_string(port);
        if (getaddrinfo(host.c_str(), port_text.c_str(), &hints, &result) != 0) {
            return false;
        }
        bool connected = false;
        for (addrinfo* item = result; item != nullptr; item = item->ai_next) {
            const int socket_fd = ::socket(
                item->ai_family, item->ai_socktype, item->ai_protocol);
            if (socket_fd < 0) {
                continue;
            }
            const int flags = fcntl(socket_fd, F_GETFL, 0);
            fcntl(socket_fd, F_SETFL, flags | O_NONBLOCK);
            const int status = ::connect(
                socket_fd, item->ai_addr, item->ai_addrlen);
            if (status == 0 || errno == EINPROGRESS) {
                if (wait_fd(socket_fd, POLLOUT, 500)) {
                    int error = 0;
                    socklen_t length = sizeof(error);
                    if (getsockopt(
                            socket_fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 &&
                        error == 0) {
                        file = socket_fd;
                        connected = true;
                        break;
                    }
                }
            }
            ::close(socket_fd);
        }
        freeaddrinfo(result);
        return connected;
    }

    bool ensure_connected() {
        if (file >= 0) {
            return true;
        }
        if (automatic && !discover_host(host, port)) {
            if (!warned) {
                std::cerr << "network HID: no receiver answered on this network\n";
                warned = true;
            }
            return false;
        }
        if (connect_once()) {
            warned = false;
            std::cerr << "network HID: connected to " << host << ":" << port
                      << "\n";
            return true;
        }
        if (!warned) {
            std::cerr << "network HID: cannot connect to " << host << ":"
                      << port << "\n";
            warned = true;
        }
        return false;
    }

    bool read_ack() {
        std::string line;
        while (line.find('\n') == std::string::npos) {
            if (!wait_fd(file, POLLIN, 300)) {
                return false;
            }
            char buffer[64];
            const ssize_t received = ::recv(file, buffer, sizeof(buffer), 0);
            if (received <= 0) {
                return false;
            }
            line.append(buffer, static_cast<std::size_t>(received));
        }
        return line.compare(0, 2, "ok") == 0;
    }
};

NetworkHidClient::NetworkHidClient(
    std::string host, int port, PipelineCounters& counters)
    : impl_(new Impl(std::move(host), port, counters)) {
    if ((impl_->host.empty() && !impl_->automatic) ||
        impl_->port <= 0 || impl_->port > 65535) {
        throw std::invalid_argument("network HID host or port is invalid");
    }
}

NetworkHidClient::~NetworkHidClient() = default;

bool NetworkHidClient::send(const HidCommand& command) {
    const auto started = std::chrono::steady_clock::now();
    if (!impl_->ensure_connected()) {
        impl_->counters.hid_failures.fetch_add(1U, std::memory_order_relaxed);
        return false;
    }
    std::ostringstream line;
    line << "{\"sequence\":" << command.sequence
         << ",\"modifier\":" << static_cast<int>(command.modifier)
         << ",\"usage\":" << static_cast<int>(command.usage)
         << ",\"hold_ms\":" << command.hold_ms
         << ",\"key\":\"" << key_name(command.usage) << "\"}\n";
    const bool accepted =
        write_all(impl_->file, line.str()) && impl_->read_ack();
    impl_->counters.hid_busy_ns.fetch_add(
        duration_ns(started, std::chrono::steady_clock::now()),
        std::memory_order_relaxed);
    if (!accepted) {
        impl_->close_file();
        impl_->counters.hid_failures.fetch_add(1U, std::memory_order_relaxed);
        return false;
    }
    impl_->counters.hid_success.fetch_add(1U, std::memory_order_relaxed);
    return true;
}

}  // namespace audio_hid
