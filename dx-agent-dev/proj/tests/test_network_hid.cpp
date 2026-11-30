#include "network_hid_client.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

int main() {
    const int server = socket(AF_INET, SOCK_STREAM, 0);
    assert(server >= 0);
    int reuse = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(bind(
               server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) ==
           0);
    assert(listen(server, 1) == 0);
    socklen_t length = sizeof(address);
    assert(getsockname(
               server, reinterpret_cast<sockaddr*>(&address), &length) == 0);
    const int port = ntohs(address.sin_port);

    std::string received;
    std::thread server_thread([&received, server]() {
        const int client = accept(server, nullptr, nullptr);
        char buffer[256];
        std::string line;
        while (line.find('\n') == std::string::npos) {
            const ssize_t count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0) {
                break;
            }
            line.append(buffer, static_cast<std::size_t>(count));
        }
        received = line;
        const char ack[] = "ok\n";
        send(client, ack, sizeof(ack) - 1, 0);
        close(client);
        close(server);
    });

    audio_hid::PipelineCounters counters;
    audio_hid::NetworkHidClient client("127.0.0.1", port, counters);
    audio_hid::HidCommand command;
    command.sequence = 7;
    command.usage = 0x04;
    command.hold_ms = 25;
    assert(client.send(command));
    server_thread.join();
    assert(received.find("\"key\":\"a\"") != std::string::npos);
    assert(received.find("\"sequence\":7") != std::string::npos);
    assert(counters.hid_success.load() == 1U);

    const int discovered_server = socket(AF_INET, SOCK_STREAM, 0);
    assert(discovered_server >= 0);
    setsockopt(
        discovered_server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in discovered_address{};
    discovered_address.sin_family = AF_INET;
    discovered_address.sin_addr.s_addr = htonl(INADDR_ANY);
    assert(bind(
               discovered_server,
               reinterpret_cast<sockaddr*>(&discovered_address),
               sizeof(discovered_address)) == 0);
    assert(listen(discovered_server, 1) == 0);
    length = sizeof(discovered_address);
    assert(getsockname(
               discovered_server,
               reinterpret_cast<sockaddr*>(&discovered_address),
               &length) == 0);
    const int discovered_port = ntohs(discovered_address.sin_port);

    const int beacon = socket(AF_INET, SOCK_DGRAM, 0);
    assert(beacon >= 0);
    setsockopt(beacon, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in beacon_address{};
    beacon_address.sin_family = AF_INET;
    beacon_address.sin_addr.s_addr = htonl(INADDR_ANY);
    beacon_address.sin_port = htons(8766);
    assert(bind(
               beacon,
               reinterpret_cast<sockaddr*>(&beacon_address),
               sizeof(beacon_address)) == 0);

    std::string discovered;
    std::thread discovery_thread(
        [&discovered, discovered_server, beacon, discovered_port]() {
            char probe[64];
            sockaddr_in sender{};
            socklen_t sender_length = sizeof(sender);
            const ssize_t probe_size = recvfrom(
                beacon,
                probe,
                sizeof(probe),
                0,
                reinterpret_cast<sockaddr*>(&sender),
                &sender_length);
            assert(probe_size > 0);
            const std::string reply =
                "AUDIOHID " + std::to_string(discovered_port) + "\n";
            sendto(
                beacon,
                reply.data(),
                reply.size(),
                0,
                reinterpret_cast<sockaddr*>(&sender),
                sender_length);
            const int client = accept(discovered_server, nullptr, nullptr);
            char buffer[256];
            std::string line;
            while (line.find('\n') == std::string::npos) {
                const ssize_t count = recv(client, buffer, sizeof(buffer), 0);
                if (count <= 0) {
                    break;
                }
                line.append(buffer, static_cast<std::size_t>(count));
            }
            discovered = line;
            const char ack[] = "ok\n";
            send(client, ack, sizeof(ack) - 1, 0);
            close(client);
            close(discovered_server);
            close(beacon);
        });

    audio_hid::PipelineCounters discovered_counters;
    audio_hid::NetworkHidClient discovered_client(
        "auto", 8765, discovered_counters);
    command.sequence = 8;
    command.usage = 0x05;
    assert(discovered_client.send(command));
    discovery_thread.join();
    assert(discovered.find("\"key\":\"b\"") != std::string::npos);
    assert(discovered_counters.hid_success.load() == 1U);

    std::cout << "test_network_hid: PASS\n";
    return 0;
}
