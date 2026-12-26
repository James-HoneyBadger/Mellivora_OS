/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ATV_PROBE_H
#define ATV_PROBE_H
#include "console.h"

int atv_probe_render(const struct atv_boot_info *info, uint32_t address,
                     volatile uint32_t *pixels, size_t capacity);
void probe_main(uint32_t address);
#endif
