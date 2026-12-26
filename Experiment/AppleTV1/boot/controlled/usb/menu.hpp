// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "adapters.hpp"
extern "C" {
#include "console.h"
}

namespace hbboot {
enum class Key { enter=13, escape=27, up=0x100, down, left, right, step, reset, play };
enum class Page { menu, details, diagnostics };
enum class Target { mellivora, vega, basic, brassyn, stock, diagnostics, count };
struct State { unsigned selected = 0; Page page = Page::menu; };
struct InputStatus {
    unsigned controllers{}, keyboards{}, mice{}, receivers{};
    bool dma_safe{};
    unsigned hubs{};
    unsigned storage_count{};
    adapters::Inspection storage{};
    bool handoff_research{};
};
struct Entry { const char* title; const char* summary; const char* detail; };
const Entry& entry(Target target);
bool key(State& state, Key event);
bool render(const State& state, const atv_boot_info& boot,
            volatile uint32_t* pixels, size_t capacity,
            const InputStatus* usb = nullptr);
}
