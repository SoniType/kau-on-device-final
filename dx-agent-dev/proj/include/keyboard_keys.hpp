#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

namespace audio_hid {

struct KeyboardKey {
    const char* name;
    std::uint8_t usage;
};

inline const KeyboardKey* keyboard_keys() {
    static const KeyboardKey keys[] = {
        {"enter", 0x28}, {"return", 0x28},
        {"escape", 0x29}, {"esc", 0x29},
        {"backspace", 0x2A},
        {"tab", 0x2B},
        {"space", 0x2C},
        {"minus", 0x2D}, {"hyphen", 0x2D},
        {"equal", 0x2E},
        {"leftbracket", 0x2F},
        {"rightbracket", 0x30},
        {"backslash", 0x31},
        {"semicolon", 0x33},
        {"quote", 0x34}, {"apostrophe", 0x34},
        {"grave", 0x35},
        {"comma", 0x36},
        {"period", 0x37},
        {"slash", 0x38},
        {"capslock", 0x39},
        {"f1", 0x3A}, {"f2", 0x3B}, {"f3", 0x3C}, {"f4", 0x3D},
        {"f5", 0x3E}, {"f6", 0x3F}, {"f7", 0x40}, {"f8", 0x41},
        {"f9", 0x42}, {"f10", 0x43}, {"f11", 0x44}, {"f12", 0x45},
        {"insert", 0x49},
        {"home", 0x4A},
        {"pageup", 0x4B},
        {"delete", 0x4C},
        {"end", 0x4D},
        {"pagedown", 0x4E},
        {"right", 0x4F},
        {"left", 0x50},
        {"down", 0x51},
        {"up", 0x52},
        {"numlock", 0x53},
        {"kp_slash", 0x54},
        {"kp_star", 0x55},
        {"kp_minus", 0x56},
        {"kp_plus", 0x57},
        {"kp_enter", 0x58},
        {"kp_1", 0x59}, {"kp_2", 0x5A}, {"kp_3", 0x5B},
        {"kp_4", 0x5C}, {"kp_5", 0x5D}, {"kp_6", 0x5E},
        {"kp_7", 0x5F}, {"kp_8", 0x60}, {"kp_9", 0x61},
        {"kp_0", 0x62},
        {"kp_dot", 0x63},
        {nullptr, 0},
    };
    return keys;
}

inline std::uint8_t keyboard_usage_from_name(const std::string& name) {
    if (name.size() == 1U && name[0] >= 'a' && name[0] <= 'z') {
        return static_cast<std::uint8_t>(0x04 + name[0] - 'a');
    }
    if (name.size() == 1U && name[0] >= 'A' && name[0] <= 'Z') {
        return static_cast<std::uint8_t>(0x04 + name[0] - 'A');
    }
    if (name.size() == 1U && name[0] >= '1' && name[0] <= '9') {
        return static_cast<std::uint8_t>(0x1E + name[0] - '1');
    }
    if (name == "0") {
        return 0x27U;
    }
    for (const KeyboardKey* key = keyboard_keys(); key->name != nullptr; ++key) {
        if (name == key->name) {
            return key->usage;
        }
    }
    throw std::invalid_argument(
        "unknown key; use a-z, 0-9, or a standard key name such as enter");
}

inline std::string keyboard_name_from_usage(std::uint8_t usage) {
    if (usage >= 0x04U && usage <= 0x1DU) {
        return std::string(1, static_cast<char>('a' + usage - 0x04U));
    }
    if (usage >= 0x1EU && usage <= 0x26U) {
        return std::string(1, static_cast<char>('1' + usage - 0x1EU));
    }
    if (usage == 0x27U) {
        return "0";
    }
    for (const KeyboardKey* key = keyboard_keys(); key->name != nullptr; ++key) {
        if (key->usage == usage) {
            return key->name;
        }
    }
    return "?";
}

}  // namespace audio_hid
