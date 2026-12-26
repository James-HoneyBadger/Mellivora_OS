/* SPDX-License-Identifier: GPL-3.0-only */
#include "probe.h"

static void field(struct atv_console *c, const char *label, uint32_t value)
{
    atv_console_write(c, label);
    atv_console_hex(c, value);
    atv_console_putc(c, '\n');
}

/* Separate the rendering path from physical pointer access so the complete
 * probe screen can be tested with a RAM-backed framebuffer.
 */
int atv_probe_render(const struct atv_boot_info *info, uint32_t address,
                     volatile uint32_t *pixels, size_t capacity)
{
    struct atv_console con;
    if (!info || !atv_console_init(&con, &info->video, pixels, capacity))
        return 0;

    atv_console_clear(&con);
    atv_console_write(&con, "MELLIVORA/OS\nAPPLE TV 1 - EFI ENTRY OK\n");
    atv_console_write(&con, "HDMI CONSOLE PROBE\n\n");
    atv_console_write(&con, "VIDEO: ");
    atv_console_uint(&con, info->video.width);
    atv_console_write(&con, " X ");
    atv_console_uint(&con, info->video.height);
    atv_console_write(&con, " X 32\n");
    field(&con, "FRAMEBUFFER: ", info->video.base);
    field(&con, "PITCH: ", info->video.pitch);
    field(&con, "BOOT ARGS: ", address);
    field(&con, "KERNEL LOAD: ", info->kernel_addr);
    field(&con, "LOADER BYTES: ", info->kernel_bytes);
    field(&con, "EFI MAP: ", info->map_addr);
    field(&con, "MAP BYTES: ", info->map_bytes);
    field(&con, "MAP STRIDE: ", info->map_stride);
    field(&con, "MAP VERSION: ", info->map_version);
    atv_console_write(&con, atv_map_metadata_valid(info) ?
                     "MAP METADATA OK\n" : "MAP METADATA INVALID\n");
    atv_console_write(&con, "\nPROBE HALTED - REMOVE USB TO RETURN\n");
    return 1;
}

/* Called by the Mach-O IA-32 entry, with the pointer provided in EAX.
 * No EFI service calls, BIOS interrupts, PCI accesses, disk I/O or kernel
 * entry yet. The only external writes are the validated framebuffer area.
 */
void probe_main(uint32_t address)
{
    struct atv_boot_info info;
    uint32_t span;
    if ((address & 3u) || !atv_ram_range(address, ATV_BOOTARGS_MIN) ||
        !atv_decode_bootargs((const uint8_t *)(uintptr_t)address,
                             ATV_BOOTARGS_MIN, &info) ||
        !atv_video_span(&info.video, &span))
        return;
    atv_probe_render(&info, address,
                     (volatile uint32_t *)(uintptr_t)info.video.base, span);
}
