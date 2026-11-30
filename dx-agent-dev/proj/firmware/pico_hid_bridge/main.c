#include "bridge_logic.h"

#include "bsp/board_api.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "hardware/watchdog.h"
#include "pico/stdlib.h"
#include "tusb.h"

#define UART_ID uart0
#define UART_BAUD 115200u
#define UART_TX_PIN 0u
#define UART_RX_PIN 1u

static bridge_state_t g_state;
static uint8_t g_packet[BRIDGE_COMMAND_SIZE];
static size_t g_packet_size;
static uint32_t g_key_started_ms;

static void send_keyboard(uint8_t modifier, uint8_t usage) {
    uint8_t keys[6] = {0, 0, 0, 0, 0, 0};
    if (!tud_hid_ready()) {
        return;
    }
    keys[0] = usage;
    tud_hid_keyboard_report(0, modifier, usage == 0u ? NULL : keys);
}

static void handle_complete_packet(void) {
    uint8_t ack[BRIDGE_ACK_SIZE];
    const int size = bridge_handle_packet(
        &g_state, g_packet, g_packet_size, ack, sizeof(ack));
    g_packet_size = 0u;
    if (size == BRIDGE_ACK_SIZE) {
        uart_write_blocking(UART_ID, ack, BRIDGE_ACK_SIZE);
    }
    if (g_state.pressed) {
        send_keyboard(g_state.modifier, g_state.usage);
        g_key_started_ms = board_millis();
    }
}

int main(void) {
    stdio_init_all();
    bridge_init(&g_state);
    uart_init(UART_ID, UART_BAUD);
    gpio_set_function(UART_TX_PIN, GPIO_FUNC_UART);
    gpio_set_function(UART_RX_PIN, GPIO_FUNC_UART);
    tusb_init();
    watchdog_enable(2000u, true);

    while (true) {
        const uint32_t now = board_millis();
        tud_task();
        watchdog_update();
        while (uart_is_readable(UART_ID)) {
            const uint8_t byte = uart_getc(UART_ID);
            if (g_packet_size == 0u && byte != 0xa5u) {
                continue;
            }
            g_packet[g_packet_size++] = byte;
            if (g_packet_size == BRIDGE_COMMAND_SIZE) {
                handle_complete_packet();
            }
        }
        if (g_state.pressed &&
            (uint32_t)(now - g_key_started_ms) >= g_state.hold_ms) {
            bridge_release_all(&g_state);
            send_keyboard(0u, 0u);
        }
    }
}
