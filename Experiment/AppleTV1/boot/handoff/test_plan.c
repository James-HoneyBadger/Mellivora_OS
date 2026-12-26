/* SPDX-License-Identifier: GPL-3.0-only */
#include "plan.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define STRIDE 48u
#define IMAGE_END 0x01100000u
#define KS 0x00300000u
#define AS 0x00B00000u
#define ARGS 0x0E000000u

static void put32(uint8_t *p, uint32_t value)
{
    for (uint32_t i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (i * 8));
}
static void put64(uint8_t *p, uint64_t value)
{
    put32(p, (uint32_t)value);
    put32(p + 4, (uint32_t)(value >> 32));
}
static void desc(uint8_t *map, uint32_t n, uint32_t type, uint64_t start,
                 uint64_t bytes, uint64_t attributes)
{
    uint8_t *p = map + n * STRIDE;
    memset(p, 0, STRIDE);
    put32(p, type);
    put64(p + 8, start);
    put64(p + 24, bytes / 4096);
    put64(p + 32, attributes);
}

static struct atv_boot_info sample(uint32_t entries)
{
    struct atv_boot_info info = {0};
    info.map_addr = 0x0E001000;
    info.map_bytes = entries * STRIDE;
    info.map_stride = STRIDE;
    info.map_version = 1;
    info.kernel_addr = ATV_IMAGE_BASE;
    info.kernel_bytes = IMAGE_END - ATV_IMAGE_BASE;
    info.tree_addr = 0x0E002000;
    info.tree_bytes = 4096;
    info.system_table = 0x0E003000;
    info.video = (struct atv_video){0xC0000000, 2, 5120, 1280, 720, 32};
    return info;
}
static void good(uint8_t *map)
{
    /* Deliberately unsorted; include runtime, high-MMIO and holes. */
    desc(map, 0, 7, IMAGE_END, 0x0E000000 - IMAGE_END, 0);
    desc(map, 1, 2, ATV_IMAGE_BASE, IMAGE_END - ATV_IMAGE_BASE, 0);
    desc(map, 2, 0, 0, ATV_IMAGE_BASE, 0);
    desc(map, 3, 7, 0x0E000000, 0x01000000, 0);
    desc(map, 4, 7, 0x0F000000, 0x00800000, UINT64_C(1) << 63);
    desc(map, 5, 11, 0xC0000000, 0x01000000, 0);
}

static enum atv_plan_result run(const struct atv_boot_info *info,
                                const uint8_t *map, struct atv_plan *plan)
{
    return atv_plan_build(info, ARGS, IMAGE_END, KS, AS, map, info->map_bytes, plan);
}
static void assert_free(const struct atv_plan *plan, uint32_t lo, uint32_t hi)
{
    for (uint32_t i = 0; i < plan->count; ++i) {
        const struct atv_e820 *e = &plan->e820[i];
        if (e->type == 1)
            assert(e->start + e->length <= lo || e->start >= hi);
    }
}

int main(void)
{
    uint8_t map[STRIDE * 6];
    struct atv_plan plan;
    struct atv_boot_info info = sample(6);
    good(map);
    assert(run(&info, map, &plan) == ATV_PLAN_OK);
    assert(plan.scratch == ATV_LIVE_END);
    assert(plan.scratch_size == ATV_SCRATCH_META + KS + AS);
    assert(plan.count > 1 && plan.count <= ATV_E820_MAX);
    uint64_t cursor = 0;
    for (uint32_t i = 0; i < plan.count; ++i) {
        assert(plan.e820[i].start == cursor);
        assert(plan.e820[i].length && plan.e820[i].attributes == 1);
        assert(plan.e820[i].type == 1 || plan.e820[i].type == 2);
        cursor += plan.e820[i].length;
    }
    assert(cursor == ATV_RAM_LIMIT);
    assert_free(&plan, 0, ATV_LIVE_END);
    assert_free(&plan, plan.scratch, plan.scratch + plan.scratch_size);
    assert_free(&plan, ARGS, ARGS + 0x4000);
    assert_free(&plan, 0x0F000000, ATV_RAM_LIMIT); /* runtime, hole */

    /* Scratch must skip protected firmware metadata in otherwise free RAM. */
    info.map_addr = ATV_LIVE_END;
    assert(run(&info, map, &plan) == ATV_PLAN_OK);
    assert(plan.scratch == ATV_LIVE_END + 4096);
    assert_free(&plan, ATV_LIVE_END, ATV_LIVE_END + 4096);

    info = sample(6);
    assert(atv_plan_build(&info, ARGS, IMAGE_END, 0, AS, map,
                          sizeof(map), &plan) == ATV_PLAN_BAD_INPUT);
    assert(atv_plan_build(&info, ARGS, IMAGE_END, KS, ATV_ARC_MAX + 1,
                          map, sizeof(map), &plan) == ATV_PLAN_BAD_INPUT);
    assert(atv_plan_build(&info, ARGS, IMAGE_END, KS, AS,
                          map, sizeof(map) - 1, &plan) == ATV_PLAN_BAD_INPUT);
    info.kernel_bytes--;
    assert(run(&info, map, &plan) == ATV_PLAN_BAD_INPUT);
    info = sample(6);
    info.map_addr = ATV_ARC_BASE;
    assert(run(&info, map, &plan) == ATV_PLAN_FIXED_CONFLICT);
    info = sample(6);
    info.tree_addr = ATV_ROOT_BASE;
    assert(run(&info, map, &plan) == ATV_PLAN_FIXED_CONFLICT);
    info = sample(6);
    info.system_table = ATV_BOOTINFO_BASE;
    assert(run(&info, map, &plan) == ATV_PLAN_FIXED_CONFLICT);

    info = sample(6);
    good(map);
    desc(map, 1, 2, ATV_IMAGE_BASE, IMAGE_END - ATV_IMAGE_BASE + 4096, 0);
    assert(run(&info, map, &plan) == ATV_PLAN_BAD_MAP); /* overlap */
    good(map);
    desc(map, 0, 7, IMAGE_END + 4096, 0x0E000000 - IMAGE_END - 4096, 0);
    assert(run(&info, map, &plan) == ATV_PLAN_FIXED_CONFLICT); /* hole */
    good(map);
    desc(map, 0, 2, IMAGE_END, 0x0E000000 - IMAGE_END, 0);
    assert(run(&info, map, &plan) == ATV_PLAN_FIXED_CONFLICT); /* extra loader data */
    good(map);
    desc(map, 0, 7, IMAGE_END, 0x0E000000 - IMAGE_END, UINT64_C(1) << 63);
    assert(run(&info, map, &plan) == ATV_PLAN_FIXED_CONFLICT); /* runtime */
    good(map);
    put64(map + 24, 0);
    assert(run(&info, map, &plan) == ATV_PLAN_BAD_MAP);
    good(map);
    put64(map + 24, UINT64_MAX);
    assert(run(&info, map, &plan) == ATV_PLAN_BAD_MAP);
    good(map);
    put64(map + 8, IMAGE_END + 1);
    assert(run(&info, map, &plan) == ATV_PLAN_BAD_MAP);
    good(map);
    desc(map, 0, 7, IMAGE_END, ATV_LIVE_END - IMAGE_END, 0);
    desc(map, 3, 0, 0x0E000000, 0x01000000, 0);
    assert(run(&info, map, &plan) == ATV_PLAN_NO_SCRATCH);
    puts("PASS: EFI descriptor sorting/bounds, reserved ranges, relocation, E820 safety");
    return 0;
}
