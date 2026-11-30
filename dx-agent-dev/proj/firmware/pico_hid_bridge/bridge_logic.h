#pragma once

#include <stddef.h>
#include <stdint.h>

#define BRIDGE_COMMAND_SIZE 13u
#define BRIDGE_ACK_SIZE 10u

typedef enum {
    BRIDGE_ACK_OK = 0,
    BRIDGE_ACK_DUPLICATE = 1,
    BRIDGE_ACK_BAD = 2,
    BRIDGE_ACK_USB = 3
} bridge_ack_status_t;

typedef struct {
    uint8_t pressed;
    uint8_t modifier;
    uint8_t usage;
    uint16_t hold_ms;
    uint32_t last_sequence;
    uint8_t has_sequence;
    uint32_t watchdog_ms;
} bridge_state_t;

void bridge_init(bridge_state_t* state);
int bridge_handle_packet(
    bridge_state_t* state,
    const uint8_t* packet,
    size_t size,
    uint8_t* ack,
    size_t ack_capacity);
void bridge_tick(bridge_state_t* state, uint32_t elapsed_ms);
void bridge_release_all(bridge_state_t* state);
