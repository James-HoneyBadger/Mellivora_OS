/* SPDX-License-Identifier: GPL-3.0-only */
#include "bootargs.h"

/* Darwin-era IA-32 boot argument ABI, version 1 revision 4.
 * Read fixed little-endian wire offsets; no Apple header is required.
 * Only the fields used by the read-only probe are decoded.
 */
static uint32_t word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int atv_ram_range(uint32_t addr, uint32_t size)
{
    return addr >= 0x1000u && size && size <= ATV_RAM_LIMIT &&
           addr <= ATV_RAM_LIMIT - size;
}

int atv_decode_bootargs(const uint8_t *raw, size_t size, struct atv_boot_info *out)
{
    if (!raw || !out || size < ATV_BOOTARGS_MIN)
        return 0;
    if (raw[0] != 4 || raw[1] || raw[2] != 1 || raw[3] || raw[1096] != 32)
        return 0;
    out->revision = 4;
    out->version = 1;
    out->map_addr = word(raw + 1028);
    out->map_bytes = word(raw + 1032);
    out->map_stride = word(raw + 1036);
    out->map_version = word(raw + 1040);
    out->video.base = word(raw + 1044);
    out->video.display = word(raw + 1048);
    out->video.pitch = word(raw + 1052);
    out->video.width = word(raw + 1056);
    out->video.height = word(raw + 1060);
    out->video.depth = word(raw + 1064);
    out->tree_addr = word(raw + 1068);
    out->tree_bytes = word(raw + 1072);
    out->kernel_addr = word(raw + 1076);
    out->kernel_bytes = word(raw + 1080);
    out->system_table = word(raw + 1092);
    return 1;
}

int atv_video_span(const struct atv_video *v, uint32_t *size)
{
    /* The A1218 has at most 256 MiB of ordinary RAM. Reject low addresses
     * rather than accidentally paint into the loader or firmware data.
     * Only the documented 32-bit XRGB-style framebuffer is attempted.
     */
    if (!v || !size || (v->display != 1 && v->display != 2) ||
        v->depth != 32 || v->base < ATV_RAM_LIMIT || (v->base & 3) ||
        v->width < 12 || v->width > 4096 ||
        v->height < 16 || v->height > 2160 ||
        v->pitch < v->width * 4u || v->pitch > 65536u || (v->pitch & 3) ||
        v->height > 32u * 1024u * 1024u / v->pitch)
        return 0;
    uint32_t bytes = v->pitch * v->height;
    if (v->base > UINT32_MAX - bytes)
        return 0;
    *size = bytes;
    return 1;
}

int atv_map_metadata_valid(const struct atv_boot_info *info)
{
    /* Metadata only: this does not establish that the map is complete,
     * nonoverlapping, or safe for a kernel allocator.
     */
    return info && info->map_version == 1 &&
           info->map_stride >= 40 && info->map_stride <= 128 &&
           !(info->map_stride & 7) && !(info->map_addr & 7) &&
           info->map_bytes <= 65536 &&
           atv_ram_range(info->map_addr, info->map_bytes) &&
           info->map_bytes % info->map_stride == 0;
}
