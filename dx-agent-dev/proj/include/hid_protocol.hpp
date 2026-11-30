#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace audio_hid {

constexpr std::uint8_t kProtocolMagic = 0xA5U;
constexpr std::uint8_t kProtocolVersion = 1U;
constexpr std::size_t kHidCommandPacketSize = 13U;
constexpr std::size_t kHidAckPacketSize = 10U;

enum class HidPacketType : std::uint8_t {
    kCommand = 1U,
    kAck = 2U,
};

enum class HidAckStatus : std::uint8_t {
    kOk = 0U,
    kDuplicate = 1U,
    kBadPacket = 2U,
    kUsbNotReady = 3U,
};

struct HidCommand {
    std::uint32_t sequence = 0;
    std::uint8_t modifier = 0;
    std::uint8_t usage = 0;
    std::uint16_t hold_ms = 20;
};

struct HidAck {
    std::uint32_t sequence = 0;
    HidAckStatus status = HidAckStatus::kBadPacket;
};

std::uint16_t crc16_ccitt(const std::uint8_t* data, std::size_t size);
std::vector<std::uint8_t> encode_hid_command(const HidCommand& command);
bool decode_hid_command(
    const std::uint8_t* data, std::size_t size, HidCommand& command);
std::vector<std::uint8_t> encode_hid_ack(const HidAck& ack);
bool decode_hid_ack(const std::uint8_t* data, std::size_t size, HidAck& ack);

}  // namespace audio_hid
