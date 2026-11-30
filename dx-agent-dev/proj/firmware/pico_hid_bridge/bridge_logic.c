#include "bridge_logic.h"

#include <string.h>

static uint16_t crc16(const uint8_t* data, size_t size) {
    uint16_t crc = 0xffffu;
    size_t i;
    int bit;
    for (i = 0; i < size; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static uint16_t read_u16(const uint8_t* data) {
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t read_u32(const uint8_t* data) {
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static void write_u16(uint8_t* data, uint16_t value) {
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
}

static void write_u32(uint8_t* data, uint32_t value) {
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
    data[2] = (uint8_t)((value >> 16) & 0xffu);
    data[3] = (uint8_t)((value >> 24) & 0xffu);
}

static int make_ack(
    uint8_t* ack, size_t capacity, uint32_t sequence,
    bridge_ack_status_t status) {
    uint16_t crc;
    if (capacity < BRIDGE_ACK_SIZE) {
        return 0;
    }
    memset(ack, 0, BRIDGE_ACK_SIZE);
    ack[0] = 0xa5u;
    ack[1] = 1u;
    ack[2] = 2u;
    write_u32(ack + 3, sequence);
    ack[7] = (uint8_t)status;
    crc = crc16(ack, 8u);
    write_u16(ack + 8, crc);
    return (int)BRIDGE_ACK_SIZE;
}

void bridge_init(bridge_state_t* state) {
    memset(state, 0, sizeof(*state));
    state->watchdog_ms = 1000u;
}

void bridge_release_all(bridge_state_t* state) {
    state->pressed = 0u;
    state->modifier = 0u;
    state->usage = 0u;
    state->hold_ms = 0u;
}

void bridge_tick(bridge_state_t* state, uint32_t elapsed_ms) {
    if (!state->pressed) {
        return;
    }
    if (elapsed_ms >= state->hold_ms || elapsed_ms >= state->watchdog_ms) {
        bridge_release_all(state);
    }
}

int bridge_handle_packet(
    bridge_state_t* state,
    const uint8_t* packet,
    size_t size,
    uint8_t* ack,
    size_t ack_capacity) {
    uint32_t sequence;
    uint16_t expected;
    uint8_t modifier;
    uint8_t usage;
    uint16_t hold_ms;

    if (packet == NULL || size != BRIDGE_COMMAND_SIZE ||
        packet[0] != 0xa5u || packet[1] != 1u || packet[2] != 1u) {
        return make_ack(ack, ack_capacity, 0u, BRIDGE_ACK_BAD);
    }
    expected = crc16(packet, BRIDGE_COMMAND_SIZE - 2u);
    if (expected != read_u16(packet + BRIDGE_COMMAND_SIZE - 2u)) {
        return make_ack(ack, ack_capacity, 0u, BRIDGE_ACK_BAD);
    }

    sequence = read_u32(packet + 3);
    modifier = packet[7];
    usage = packet[8];
    hold_ms = read_u16(packet + 9);
    if (usage == 0u || hold_ms == 0u) {
        return make_ack(ack, ack_capacity, sequence, BRIDGE_ACK_BAD);
    }
    if (state->has_sequence && sequence == state->last_sequence) {
        return make_ack(ack, ack_capacity, sequence, BRIDGE_ACK_DUPLICATE);
    }

    state->has_sequence = 1u;
    state->last_sequence = sequence;
    state->pressed = 1u;
    state->modifier = modifier;
    state->usage = usage;
    state->hold_ms = hold_ms;
    return make_ack(ack, ack_capacity, sequence, BRIDGE_ACK_OK);
}
