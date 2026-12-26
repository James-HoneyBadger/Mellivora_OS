// SPDX-License-Identifier: GPL-3.0-only
#include "input.hpp"

namespace hbboot::input {
namespace {
uint16_t word(const uint8_t* p) { return uint16_t(p[0] | (unsigned(p[1]) << 8)); }

bool known_ir(uint16_t vendor, uint16_t product) {
    return vendor == 0x05ac && (product == 0x8240 || product == 0x8241 ||
                               product == 0x8242 || product == 0x8243 ||
                               product == 0x1440);
}

bool keyboard(ReportState& s, const uint8_t* p, size_t n, Key& key) {
    if (n != 8 || p[1]) return false;
    for (unsigned i = 2; i < 8; ++i)
        if (p[i] >= 1 && p[i] <= 3) return false; // rollover: keep old state
    bool emitted = false;
    for (unsigned i = 2; i < 8; ++i) {
        bool held = false;
        for (uint8_t prev : s.keys) if (prev == p[i]) held = true;
        if (held || emitted || (p[0] & 0xDD)) continue; // reject Ctrl/Alt/GUI chords
        const unsigned k=p[i];
        const bool shift=(p[0]&0x22u)!=0;
        unsigned ch=0;
        if(k>=4&&k<=29)ch=(shift?'A':'a')+k-4;
        else if(k>=30&&k<=39)ch=(shift?"!@#$%^&*()":"1234567890")[k-30];
        else if(k>=45&&k<=56)ch=(shift?"_+{}|~:\"~<>?":"-=[]\\#;'`,./")[k-45];
        else switch(k){
        case 40: key=Key::enter; break;
        case 41: key=Key::escape; break;
        case 42: ch=8; break;
        case 43: ch=9; break;
        case 44: ch=' '; break;
        case 0x52: key=Key::up; break;
        case 0x51: key=Key::down; break;
        case 0x50: key=Key::left; break;
        case 0x4F: key=Key::right; break;
        default: continue;
        }
        if(ch)key=static_cast<Key>(ch);
        emitted = true;
    }
    for (unsigned i = 0; i < 6; ++i) s.keys[i] = p[i + 2];
    return emitted;
}

bool mouse(ReportState& s, const uint8_t* p, size_t n, Key& key) {
    if (n < 3 || n > 8) return false;
    unsigned fresh = p[0] & ~s.buttons;
    s.buttons = p[0];
    if (fresh & 1u) { key = Key::enter; return true; }
    if (fresh & 2u) { key = Key::escape; return true; }
    s.x += int8_t(p[1]); s.y += int8_t(p[2]);
    if (s.x >= 24 || s.x <= -24 || s.y >= 24 || s.y <= -24) {
        int ax = s.x < 0 ? -s.x : s.x, ay = s.y < 0 ? -s.y : s.y;
        key = ax >= ay ? (s.x < 0 ? Key::left : Key::right)
                      : (s.y < 0 ? Key::up : Key::down);
        s.x = s.y = 0;
        return true;
    }
    return false;
}

bool ir_key(unsigned index, Key& key) {
    switch (index) {
    case 1: key = Key::escape; break; // MENU
    case 2: key = Key::play; break;
    case 3: key = Key::right; break;
    case 4: key = Key::left; break;
    case 5: key = Key::up; break;
    case 6: key = Key::down; break;
    case 7: key = Key::enter; break;
    default: return false;
    }
    return true;
}

// Apple proprietary five-byte HID format. First valid press selects a
// remote for this boot only. Never send pairing or configuration writes.
bool infrared(ReportState& s, const uint8_t* p, size_t n, uint32_t now, Key& key) {
    if (n != 5) return false;
    if (p[0] == 0x26) {
        if (!s.bound || s.last < 3 || s.last > 6 ||
            uint32_t(now - s.seen) > 180) return false;
        bool empty = !(p[1] | p[2] | p[3] | p[4]);
        if (!empty && (p[1] != 0x87 || p[2] != 0xEE ||
                       p[3] != s.remote || (p[4] & 0xFEu) / 2 != s.last))
            return false;
        s.seen = now;
        if (uint32_t(now - s.emitted) < 100) return false;
        s.emitted = now;
        return ir_key(s.last, key);
    }
    if (p[0] != 0x25 || p[1] != 0x87 || p[2] != 0xEE ||
        (s.bound && p[3] != s.remote)) return false;
    unsigned code = p[4] & 0xFEu;
    if (code == 0x5C || code == 0x5E) {
        s.prefix = code == 0x5C ? 7 : 2;
        s.prefix_id = p[3];
        s.prefix_ms = now;
        return false;
    }
    unsigned index = code / 2;
    if (index == 2 && s.prefix && s.prefix_id == p[3] &&
        uint32_t(now - s.prefix_ms) <= 250) index = s.prefix;
    s.prefix = 0;
    if (index < 1 || index > 7 || (index == 7 && code != 4)) return false;
    s.bound = true;
    s.remote = p[3];
    s.last = uint8_t(index);
    s.seen = s.emitted = now;
    return ir_key(index, key);
}
}

bool select_hid(const uint8_t* p, size_t n, uint16_t vendor,
                uint16_t product, bool low_speed, Device& device) {
    device = {};
    if (!p || n < 9 || n > 512 || p[0] != 9 || p[1] != 2 ||
        word(p + 2) != n || !p[4] || p[4] > 8 || !p[5]) return false;
    Kind kind = Kind::none;
    uint8_t interface = 0, endpoints = 0;
    unsigned seen = 0;
    for (size_t pos = 9; pos < n;) {
        unsigned len = p[pos], typ = pos + 1 < n ? p[pos + 1] : 0;
        if (len < 2 || len > n - pos) return false;
        const uint8_t* d = p + pos;
        if (typ == 4) {
            if (len < 9 || endpoints || d[5] != 3 || d[3] || d[2] >= p[4] ||
                (seen & (1u << d[2]))) return false; // only unique alt-0 HID interfaces
            interface = d[2]; endpoints = d[4];
            seen |= 1u << interface;
            kind = Kind::none;
            {
                if (known_ir(vendor, product)) kind = Kind::infrared;
                else if (d[6] == 1 && d[7] == 1) kind = Kind::keyboard;
                else if (d[6] == 1 && d[7] == 2) kind = Kind::mouse;
            }
        } else if (typ == 5) {
            if (len < 7 || !endpoints) return false;
            --endpoints;
            unsigned max = word(d + 4);
            unsigned min = kind == Kind::keyboard ? 8 : kind == Kind::mouse ? 3 : 5;
            if (kind != Kind::none && device.kind == Kind::none &&
                (d[2] & 0xF0) == 0x80 && (d[2] & 15) &&
                (d[3] & 3) == 3 && max >= min && max <= (low_speed ? 8u : 64u) &&
                d[6]) {
                device = {kind, p[5], interface, uint8_t(d[2] & 15),
                          uint8_t(max), d[6]};
            }
        }
        pos += len;
    }
    return !endpoints && seen == (1u << p[4]) - 1u && device.kind != Kind::none;
}

bool report(Kind kind, ReportState& s, const uint8_t* p, size_t n,
            uint32_t now, Key& key) {
    if (!p) return false;
    switch (kind) {
    case Kind::keyboard: return keyboard(s, p, n, key);
    case Kind::mouse: return mouse(s, p, n, key);
    case Kind::infrared: return infrared(s, p, n, now, key);
    default: return false;
    }
}
}
