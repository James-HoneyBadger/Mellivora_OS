// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace hbboot::hub {
constexpr unsigned max_ports = 8;
constexpr uint16_t connected = 0x0001, enabled = 0x0002, suspended = 0x0004,
    overcurrent = 0x0008, resetting = 0x0010, powered = 0x0100,
    low_speed = 0x0200, high_speed = 0x0400;
constexpr uint16_t change_mask = 0x001F;
constexpr unsigned port_enable = 1, port_reset = 4, port_power = 8;
struct Endpoint { uint8_t config{}, number{}, packet{}, interval{}; };
struct Descriptor { uint8_t ports{}, power_mode{}; uint16_t delay_ms{}; };
struct PortStatus { uint16_t status{}, change{}; };

inline uint16_t le16(const uint8_t* p) {
    return uint16_t(p[0] | unsigned(p[1]) << 8);
}
inline unsigned bitmap_bytes(unsigned ports) { return (ports + 8) / 8; }

// A single alt-0 hub interface, one interrupt IN endpoint. No composite
// configurations, transaction translators, or vendor-specific descriptors.
inline bool select(const uint8_t* p, size_t n, Endpoint& out) {
    out = {};
    if (!p || n < 9 || n > 512 || p[0] != 9 || p[1] != 2 ||
        le16(p+2) != n || p[4] != 1 || !p[5]) return false;
    bool interface_seen = false;
    for (size_t pos = 9; pos < n;) {
        unsigned length = p[pos];
        if (length < 2 || length > n-pos) return false;
        const uint8_t* d = p+pos;
        if (d[1] == 4) {
            if (length < 9 || interface_seen || d[2] || d[3] ||
                d[4] != 1 || d[5] != 9 || d[6] || d[7]) return false;
            interface_seen = true;
        } else if (d[1] == 5) {
            if (length < 7 || !interface_seen || out.number ||
                (d[2] & 0xF0u) != 0x80u || !(d[2]&15) ||
                (d[3]&3) != 3 || !d[6]) return false;
            unsigned packet = le16(d+4);
            if (!packet || packet > 64) return false;
            out = {p[5], uint8_t(d[2]&15), uint8_t(packet), d[6]};
        }
        pos += length;
    }
    return interface_seen && out.number;
}

inline bool descriptor(const uint8_t* p, size_t n, Descriptor& out) {
    out = {};
    if (!p || n < 7 || p[0] != n || p[1] != 0x29 ||
        !p[2] || p[2] > max_ports) return false;
    // Older USB 1.1 hubs may omit the unused hub bit from the trailing
    // power-control mask. Require the full DeviceRemovable bitmap and
    // either bounded mask length; neither mask is used for transfers.
    unsigned bytes = bitmap_bytes(p[2]);
    if (n != 7 + 2*bytes && n != 7 + bytes + (p[2]+7)/8) return false;
    unsigned mode = le16(p+3) & 3u;
    if (mode == 3) return false;
    out = {p[2], uint8_t(mode), uint16_t(unsigned(p[5])*2)};
    return true;
}

inline bool status(const uint8_t* p, size_t n, PortStatus& out) {
    if (!p || n != 4) return false;
    out = {le16(p), le16(p+2)};
    return !(out.change & ~change_mask);
}

inline bool bitmap(const uint8_t* p, size_t n, unsigned ports, uint16_t& out) {
    if (!p || !ports || ports > max_ports || n != bitmap_bytes(ports)) return false;
    out = p[0];
    if (n == 2) out |= uint16_t(p[1]) << 8;
    return !(out & ~((1u << (ports+1))-1));
}
inline bool unsafe(const PortStatus& s) {
    return ((s.status | s.change) & overcurrent) != 0;
}
inline bool usable(const PortStatus& s) {
    return (s.status & (connected | powered)) == (connected | powered) &&
           !(s.status & (high_speed | overcurrent | suspended));
}
// Disjoint fixed per-controller addresses: roots 1..2 and ports 3..18.
inline uint8_t child_address(unsigned root, unsigned port) {
    return root < 2 && port >= 1 && port <= max_ports
        ? uint8_t(3 + root*max_ports + port-1) : 0;
}
}
