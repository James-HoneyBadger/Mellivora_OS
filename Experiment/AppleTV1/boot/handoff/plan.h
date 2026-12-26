/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ATV_HANDOFF_PLAN_H
#define ATV_HANDOFF_PLAN_H
#include "../bootargs.h"
#include "layout.h"

#define ATV_EFI_MAX 128u

struct atv_plan {
    uint32_t scratch, scratch_size, count;
    struct atv_e820 e820[ATV_E820_MAX];
};

enum atv_plan_result {
    ATV_PLAN_OK = 0, ATV_PLAN_BAD_INPUT, ATV_PLAN_BAD_MAP,
    ATV_PLAN_FIXED_CONFLICT, ATV_PLAN_NO_SCRATCH, ATV_PLAN_MAP_FULL
};

/* All offsets and lengths are physical. No physical writes in this function.
 * The loaded image is the exact linked Mach-O range, not all firmware data.
 */
enum atv_plan_result atv_plan_build(const struct atv_boot_info *info,
    uint32_t args_addr, uint32_t image_end, uint32_t kernel_size,
    uint32_t archive_size, const uint8_t *map, size_t map_size,
    struct atv_plan *out);
#endif
