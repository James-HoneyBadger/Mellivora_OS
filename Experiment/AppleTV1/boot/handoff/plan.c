/* SPDX-License-Identifier: GPL-3.0-only */
#include "plan.h"

#define PAGE 4096u
#define EFI_RUNTIME (UINT64_C(1) << 63)
struct zone { uint64_t lo, hi; uint32_t type, runtime; };
struct range { uint32_t lo, hi; };

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t read64(const uint8_t *p)
{
    return (uint64_t)read32(p) | ((uint64_t)read32(p + 4) << 32);
}
static uint32_t page_up(uint32_t v)
{
    return (v + PAGE - 1) & ~(PAGE - 1);
}
static int overlap(uint32_t a, uint32_t b, struct range r)
{
    return a < r.hi && r.lo < b;
}
static int protect(struct range *r, uint32_t addr, uint32_t bytes)
{
    if (!atv_ram_range(addr, bytes))
        return 0;
    r->lo = addr & ~(PAGE - 1);
    r->hi = page_up(addr + bytes);
    return 1;
}
static int conventional(const struct zone *z)
{
    return z->type == 7 && !z->runtime;
}
static int loader_owned(const struct zone *z, uint64_t lo, uint64_t hi,
                        uint32_t image_end)
{
    return !z->runtime && (z->type == 1 || z->type == 2) &&
           lo >= ATV_IMAGE_BASE && hi <= image_end;
}
static int emit(struct atv_plan *out, uint32_t lo, uint32_t hi, uint32_t type)
{
    if (lo == hi)
        return 1;
    if (lo > hi)
        return 0;
    if (out->count) {
        struct atv_e820 *last = &out->e820[out->count - 1];
        if (last->type == type && last->start + last->length == lo) {
            last->length += hi - lo;
            return 1;
        }
    }
    if (out->count == ATV_E820_MAX)
        return 0;
    struct atv_e820 *e = &out->e820[out->count++];
    e->start = lo;
    e->length = hi - lo;
    e->type = type;
    e->attributes = 1;
    return 1;
}

enum atv_plan_result atv_plan_build(const struct atv_boot_info *info,
    uint32_t args_addr, uint32_t image_end, uint32_t kernel_size,
    uint32_t archive_size, const uint8_t *map, size_t map_size,
    struct atv_plan *out)
{
    struct zone zones[ATV_EFI_MAX];
    struct range protected[5]; /* args, map, device tree, system table, scratch */
    uint32_t np = 0, count, fb_size;
    if (!out)
        return ATV_PLAN_BAD_INPUT;
    out->count = out->scratch = out->scratch_size = 0;
    if (!info || !map || !atv_map_metadata_valid(info) ||
        map_size != info->map_bytes || !atv_video_span(&info->video, &fb_size) ||
        !kernel_size || kernel_size > ATV_KERNEL_MAX ||
        archive_size < 12 || archive_size > ATV_ARC_MAX ||
        image_end <= ATV_IMAGE_BASE || image_end > ATV_LIVE_END ||
        (image_end & (PAGE - 1)) || info->kernel_addr != ATV_IMAGE_BASE ||
        !atv_ram_range(info->kernel_addr, info->kernel_bytes) ||
        info->kernel_bytes < image_end - ATV_IMAGE_BASE ||
        !protect(&protected[np++], args_addr, ATV_BOOTARGS_BYTES) ||
        !protect(&protected[np++], info->map_addr, info->map_bytes))
        return ATV_PLAN_BAD_INPUT;
    if (info->tree_addr || info->tree_bytes) {
        if (!protect(&protected[np++], info->tree_addr, info->tree_bytes))
            return ATV_PLAN_BAD_INPUT;
    }
    if (info->system_table && info->system_table < ATV_RAM_LIMIT) {
        if (!protect(&protected[np++], info->system_table, 1))
            return ATV_PLAN_BAD_INPUT;
    }
    /* The Apple TV build uses a high boot-info page / stack. No low-memory
     * BDA/IVT writes. Preserve firmware structures even if marked conventional.
     */
    for (uint32_t i = 0; i < np; ++i)
        if (overlap(ATV_KERNEL_BASE, ATV_LIVE_END, protected[i]))
            return ATV_PLAN_FIXED_CONFLICT;

    count = info->map_bytes / info->map_stride;
    if (!count || count > ATV_EFI_MAX)
        return ATV_PLAN_BAD_MAP;

    /* Decode every entry and sort by physical start; reject overlaps even
     * above the target RAM limit. Unknown and runtime types stay reserved.
     */
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = map + i * info->map_stride;
        uint64_t lo = read64(p + 8), pages = read64(p + 24);
        if (!pages || (lo & (PAGE - 1)) ||
            pages > (UINT64_MAX >> 12) || lo > UINT64_MAX - (pages << 12))
            return ATV_PLAN_BAD_MAP;
        struct zone z = {lo, lo + (pages << 12), read32(p),
                         !!(read64(p + 32) & EFI_RUNTIME)};
        uint32_t j = i;
        while (j && zones[j - 1].lo > z.lo) {
            zones[j] = zones[j - 1];
            --j;
        }
        zones[j] = z;
    }
    for (uint32_t i = 1; i < count; ++i)
        if (zones[i - 1].hi > zones[i].lo)
            return ATV_PLAN_BAD_MAP;

    /* Every byte of the legacy fixed kernel/program/paging/archive/root
     * window must be safe: conventional RAM or our exact old loader image.
     * Do not reclaim generic boot-service or runtime allocations.
     */
    uint64_t cursor = ATV_KERNEL_BASE;
    for (uint32_t i = 0; i < count && cursor < ATV_LIVE_END; ++i) {
        const struct zone *z = &zones[i];
        if (z->hi <= cursor)
            continue;
        if (z->lo > cursor)
            return ATV_PLAN_FIXED_CONFLICT;
        uint64_t hi = z->hi < ATV_LIVE_END ? z->hi : ATV_LIVE_END;
        if (!conventional(z) && !loader_owned(z, cursor, hi, image_end))
            return ATV_PLAN_FIXED_CONFLICT;
        cursor = hi;
    }
    if (cursor != ATV_LIVE_END)
        return ATV_PLAN_FIXED_CONFLICT;

    /* Relocate the trampoline, map, handoff record and both complete payloads
     * into a disjoint conventional-memory allocation above the live root.
     */
    uint32_t need = page_up(ATV_SCRATCH_META + kernel_size + archive_size);
    for (uint32_t i = 0; i < count && !out->scratch; ++i) {
        const struct zone *z = &zones[i];
        if (!conventional(z) || z->hi <= ATV_LIVE_END || z->lo >= ATV_RAM_LIMIT)
            continue;
        uint32_t lo = z->lo < ATV_LIVE_END ? ATV_LIVE_END : (uint32_t)z->lo;
        uint32_t hi = z->hi > ATV_RAM_LIMIT ? ATV_RAM_LIMIT : (uint32_t)z->hi;
        while (lo <= hi && need <= hi - lo) {
            uint32_t next = lo;
            for (uint32_t n = 0; n < np; ++n)
                if (overlap(lo, lo + need, protected[n]) && protected[n].hi > next)
                    next = protected[n].hi;
            if (next == lo) {
                out->scratch = lo;
                out->scratch_size = need;
                break;
            }
            lo = next;
        }
    }
    if (!out->scratch)
        return ATV_PLAN_NO_SCRATCH;
    protected[np++] = (struct range){out->scratch, out->scratch + need};

    /* E820 projection for Mellivora: [0,52 MiB) reserved, holes reserved,
     * scratch and all firmware metadata reserved, only verified conventional
     * RAM within the physical 256 MiB ceiling is exposed as type 1.
     */
    uint32_t emitted = 0, free_bytes = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const struct zone *z = &zones[i];
        if (!conventional(z) || z->hi <= ATV_LIVE_END || z->lo >= ATV_RAM_LIMIT)
            continue;
        uint32_t lo = z->lo < ATV_LIVE_END ? ATV_LIVE_END : (uint32_t)z->lo;
        uint32_t hi = z->hi > ATV_RAM_LIMIT ? ATV_RAM_LIMIT : (uint32_t)z->hi;
        while (lo < hi) {
            uint32_t first = hi, after = hi;
            for (uint32_t n = 0; n < np; ++n) {
                if (!overlap(lo, hi, protected[n]))
                    continue;
                uint32_t start = protected[n].lo < lo ? lo : protected[n].lo;
                if (start < first) {
                    first = start;
                    after = protected[n].hi < hi ? protected[n].hi : hi;
                }
            }
            if (lo < first) {
                if (!emit(out, emitted, lo, 2) || !emit(out, lo, first, 1))
                    return ATV_PLAN_MAP_FULL;
                emitted = first;
                free_bytes += first - lo;
            }
            lo = after;
        }
    }
    if (!emit(out, emitted, ATV_RAM_LIMIT, 2))
        return ATV_PLAN_MAP_FULL;
    if (free_bytes < 16u * 1024u * 1024u)
        return ATV_PLAN_NO_SCRATCH;
    return ATV_PLAN_OK;
}
