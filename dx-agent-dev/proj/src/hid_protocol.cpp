#include "hid_protocol.hpp"

namespace audio_hid {
namespace {

void put_u16(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint16_t value) {
    bytes[at] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[at + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void put_u32(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint32_t value) {
    for (std::size_t i = 0; i < 4U; ++i) {
        bytes[at + i] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
    }
}

std::uint16_t get_u16(const std::uint8_t* bytes, std::size_t at) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[at]) |
        (static_cast<std::uint16_t>(bytes[at + 1U]) << 8U));
}

std::uint32_t get_u32(const std::uint8_t* bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4U; ++i) {
        value |= static_cast<std::uint32_t>(bytes[at + i]) << (8U * i);
    }
    return value;
}

bool valid_header(
    const std::uint8_t* data, std::size_t size,
    std::size_t expected_size, HidPacketType expected_type) {
    if (data == nullptr || size != expected_size) {
        return false;
    }
    if (data[0] != kProtocolMagic || data[1] != kProtocolVersion ||
        data[2] != static_cast<std::uint8_t>(expected_type)) {
        return false;
    }
    const std::uint16_t expected_crc = get_u16(data, expected_size - 2U);
    return expected_crc == crc16_ccitt(data, expected_size - 2U);
}

}  // namespace

std::uint16_t crc16_ccitt(const std::uint8_t* data, std::size_t size) {
    std::uint16_t crc = 0xFFFFU;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<std::uint16_t>(data[i]) << 8U;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000U) != 0U
                      ? static_cast<std::uint16_t>((crc << 1U) ^ 0x1021U)
                      : static_cast<std::uint16_t>(crc << 1U);
        }
    }
    return crc;
}

std::vector<std::uint8_t> encode_hid_command(const HidCommand& command) {
    std::vector<std::uint8_t> bytes(kHidCommandPacketSize, 0U);
    bytes[0] = kProtocolMagic;
    bytes[1] = kProtocolVersion;
    bytes[2] = static_cast<std::uint8_t>(HidPacketType::kCommand);
    put_u32(bytes, 3U, command.sequence);
    bytes[7] = command.modifier;
    bytes[8] = command.usage;
    put_u16(bytes, 9U, command.hold_ms);
    put_u16(bytes, 11U, crc16_ccitt(bytes.data(), 11U));
    return bytes;
}

bool decode_hid_command(
    const std::uint8_t* data, std::size_t size, HidCommand& command) {
    if (!valid_header(
            data, size, kHidCommandPacketSize, HidPacketType::kCommand)) {
        return false;
    }
    command.sequence = get_u32(data, 3U);
    command.modifier = data[7];
    command.usage = data[8];
    command.hold_ms = get_u16(data, 9U);
    return command.usage != 0U && command.hold_ms > 0U;
}

std::vector<std::uint8_t> encode_hid_ack(const HidAck& ack) {
    std::vector<std::uint8_t> bytes(kHidAckPacketSize, 0U);
    bytes[0] = kProtocolMagic;
    bytes[1] = kProtocolVersion;
    bytes[2] = static_cast<std::uint8_t>(HidPacketType::kAck);
    put_u32(bytes, 3U, ack.sequence);
    bytes[7] = static_cast<std::uint8_t>(ack.status);
    put_u16(bytes, 8U, crc16_ccitt(bytes.data(), 8U));
    return bytes;
}

bool decode_hid_ack(const std::uint8_t* data, std::size_t size, HidAck& ack) {
    if (!valid_header(data, size, kHidAckPacketSize, HidPacketType::kAck)) {
        return false;
    }
    ack.sequence = get_u32(data, 3U);
    ack.status = static_cast<HidAckStatus>(data[7]);
    return true;
}

}  // namespace audio_hid
