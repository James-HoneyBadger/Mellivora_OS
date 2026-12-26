/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ATV_BOOTARGS_H
#define ATV_BOOTARGS_H
#include <stddef.h>
#include <stdint.h>

#define ATV_RAM_LIMIT 0x10000000u
#define ATV_BOOTARGS_MIN 1097u
#define ATV_BOOTARGS_BYTES 1128u

struct atv_video {
    uint32_t base, display, pitch, width, height, depth;
};

struct atv_boot_info {
    uint16_t revision, version;
    uint32_t map_addr, map_bytes, map_stride, map_version;
    struct atv_video video;
    uint32_t kernel_addr, kernel_bytes;
    uint32_t tree_addr, tree_bytes, system_table;
};

int atv_ram_range(uint32_t addr, uint32_t size);
int atv_decode_bootargs(const uint8_t *raw, size_t size, struct atv_boot_info *out);
int atv_video_span(const struct atv_video *video, uint32_t *size);
int atv_map_metadata_valid(const struct atv_boot_info *info);
#endif
