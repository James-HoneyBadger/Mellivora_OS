// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "menu.hpp"

namespace hbboot::input {
enum class Kind : uint8_t { none, keyboard, mouse, infrared };
struct Device {
    Kind kind{};
    uint8_t config{}, interface{}, endpoint{}, packet{}, interval{};
};
struct ReportState {
    uint8_t keys[6]{}, buttons{};
    int16_t x{}, y{};
    bool bound{};
    uint8_t remote{}, last{}, prefix{}, prefix_id{};
    uint32_t seen{}, emitted{}, prefix_ms{};
};

bool select_hid(const uint8_t* config, size_t size, uint16_t vendor,
                uint16_t product, bool low_speed, Device& device);
bool report(Kind kind, ReportState& state, const uint8_t* data, size_t size,
            uint32_t now_ms, Key& key);
}
