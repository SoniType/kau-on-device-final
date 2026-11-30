#include "bridge_logic.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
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

static void put_u16(uint8_t* data, uint16_t value) {
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
}

static void put_u32(uint8_t* data, uint32_t value) {
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
    data[2] = (uint8_t)((value >> 16) & 0xffu);
    data[3] = (uint8_t)((value >> 24) & 0xffu);
}

static void make_command(uint8_t* packet, uint32_t sequence, uint8_t usage) {
    memset(packet, 0, BRIDGE_COMMAND_SIZE);
    packet[0] = 0xa5u;
    packet[1] = 1u;
    packet[2] = 1u;
    put_u32(packet + 3, sequence);
    packet[8] = usage;
    put_u16(packet + 9, 25u);
    put_u16(packet + 11, crc16(packet, 11u));
}

int main(void) {
    bridge_state_t state;
    uint8_t packet[BRIDGE_COMMAND_SIZE];
    uint8_t ack[BRIDGE_ACK_SIZE];
    int size;

    bridge_init(&state);
    make_command(packet, 7u, 0x04u);
    size = bridge_handle_packet(
        &state, packet, sizeof(packet), ack, sizeof(ack));
    assert(size == BRIDGE_ACK_SIZE);
    assert(ack[7] == BRIDGE_ACK_OK);
    assert(state.pressed && state.usage == 0x04u);

    size = bridge_handle_packet(
        &state, packet, sizeof(packet), ack, sizeof(ack));
    assert(ack[7] == BRIDGE_ACK_DUPLICATE);
    assert(state.usage == 0x04u);

    packet[4] ^= 0x80u;
    size = bridge_handle_packet(
        &state, packet, sizeof(packet), ack, sizeof(ack));
    assert(ack[7] == BRIDGE_ACK_BAD);

    bridge_tick(&state, 25u);
    assert(!state.pressed);

    bridge_init(&state);
    make_command(packet, 8u, 0x05u);
    bridge_handle_packet(&state, packet, sizeof(packet), ack, sizeof(ack));
    bridge_tick(&state, 1000u);
    assert(!state.pressed);

    printf("test_bridge_logic: PASS\n");
    return 0;
}
