/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ATV_HANDOFF_LAYOUT_H
#define ATV_HANDOFF_LAYOUT_H
#include <stdint.h>

#define ATV_IMAGE_BASE     0x00100000u
#define ATV_KERNEL_BASE    0x00100000u
#define ATV_KERNEL_MAX     0x00400000u
#define ATV_KERNEL_STACK   0x007F0000u
#define ATV_BOOTINFO_BASE  0x007F0000u
#define ATV_ARC_BASE       0x00800000u
#define ATV_ARC_MAX        0x00C00000u
#define ATV_ROOT_BASE      0x01400000u
#define ATV_ROOT_SECTORS   65536u
#define ATV_LIVE_END       0x03400000u
#define ATV_SCRATCH_META   0x00010000u
#define ATV_E820_OFFSET    0x00001000u
#define ATV_E820_MAX       384u
#define ATV_PLATFORM       0x31565441u  /* ATV1 */
#define ATV_KERNEL_ACK     0x4B4F3156u  /* V1OK */

struct atv_e820 {
    uint64_t start, length;
    uint32_t type, attributes;
};

struct atv_handoff_info {
    /* Same first 44 bytes as the BIOS live contract, at ATV_BOOTINFO_BASE. */
    uint32_t drive, map_count, map_ptr, live;
    uint32_t archive_base, archive_size, root_base, root_sectors;
    uint32_t kernel_size, boot_mode, archive_header;
    /* Apple TV-specific tail. */
    uint32_t platform, fb_base, fb_pitch, fb_width, fb_height, fb_depth;
    uint32_t ack, scratch_base, scratch_size;
};

struct atv_transfer {
    uint32_t kernel_src, kernel_size, archive_src, archive_size;
    uint32_t info_src, info_size, stack_top;
    uint16_t gdt_limit;
    uint32_t gdt_base;
} __attribute__((packed));

_Static_assert(sizeof(struct atv_e820) == 24, "E820 ABI");
_Static_assert(sizeof(struct atv_handoff_info) == 80, "handoff ABI");
_Static_assert(sizeof(struct atv_transfer) == 34, "trampoline ABI");
#endif
