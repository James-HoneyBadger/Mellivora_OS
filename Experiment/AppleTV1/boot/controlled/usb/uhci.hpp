// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "input.hpp"

namespace hbboot::usb {
using Status = InputStatus;
bool start(const atv_boot_info& info, uint32_t args_address, Status& status);
// Returns one event at most per call, with bounded waits.
bool poll(Key& event, Status& status);
#ifdef HB_BOOT_HANDOFF_QEMU
bool confirm(const atv_boot_info& info,uint32_t args,unsigned target,Status& status);
#endif
}
