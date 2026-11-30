#include "tusb.h"

#include <string.h>

enum {
    ITF_NUM_HID = 0,
    ITF_NUM_TOTAL
};

#define EPNUM_HID 0x81u
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)

static uint8_t const kReportDescriptor[] = {
    TUD_HID_REPORT_DESC_KEYBOARD()};

static tusb_desc_device_t const kDevice = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x2E8A,
    .idProduct = 0x2040,
    .bcdDevice = 0x0100,
    .iManufacturer = 0x01,
    .iProduct = 0x02,
    .iSerialNumber = 0x03,
    .bNumConfigurations = 0x01};

static uint8_t const kConfiguration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_HID_DESCRIPTOR(
        ITF_NUM_HID, 0, HID_ITF_PROTOCOL_KEYBOARD, sizeof(kReportDescriptor),
        EPNUM_HID, CFG_TUD_HID_EP_BUFSIZE, 10)};

static char const* kStrings[] = {
    (const char[]){0x09, 0x04},
    "DEEPX",
    "Audio HID Bridge",
    "0001",
};

static uint16_t kStringBuffer[32];

uint8_t const* tud_descriptor_device_cb(void) {
    return (uint8_t const*)&kDevice;
}

uint8_t const* tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return kConfiguration;
}

uint16_t const* tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    uint8_t count;
    (void)langid;
    if (index == 0) {
        memcpy(&kStringBuffer[1], kStrings[0], 2);
        count = 1;
    } else {
        const char* text;
        size_t length;
        if (index >= sizeof(kStrings) / sizeof(kStrings[0])) {
            return NULL;
        }
        text = kStrings[index];
        length = strlen(text);
        if (length > 31u) {
            length = 31u;
        }
        count = (uint8_t)length;
        for (uint8_t i = 0; i < count; ++i) {
            kStringBuffer[1u + i] = (uint16_t)text[i];
        }
    }
    kStringBuffer[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2u * count + 2u));
    return kStringBuffer;
}

uint8_t const* tud_hid_descriptor_report_cb(uint8_t instance) {
    (void)instance;
    return kReportDescriptor;
}

uint16_t tud_hid_get_report_cb(
    uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
    uint8_t* buffer, uint16_t request_length) {
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)request_length;
    return 0;
}

void tud_hid_set_report_cb(
    uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
    uint8_t const* buffer, uint16_t buffer_size) {
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)buffer_size;
}
