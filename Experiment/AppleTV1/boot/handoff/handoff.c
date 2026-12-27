/* SPDX-License-Identifier: GPL-3.0-only */
#include "../console.h"
#include "plan.h"

extern const uint8_t atv_payload_kernel[], atv_payload_kernel_end[];
extern const uint8_t atv_payload_archive[], atv_payload_archive_end[];
extern const uint32_t atv_payload_crc[2];
extern const uint8_t atv_image_end[], atv_thunk_start[], atv_thunk_end[];
extern const uint8_t atv_thunk_gdt[];
extern void atv_enter_relocated(uint32_t entry, uint32_t params) __attribute__((noreturn));

/* File-backed so the Mach-O does not depend on implicit BSS zeroing. */
static struct atv_plan plan __attribute__((section(".data"))) = {0};

static void copy_bytes(uint32_t dst, const void *src, uint32_t size)
{
    uint8_t *d = (uint8_t *)(uintptr_t)dst;
    const uint8_t *s = src;
    while (size--)
        *d++ = *s++;
}
static uint32_t crc32c(const uint8_t *p, uint32_t size)
{
    uint32_t table[256];
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t v = i;
        for (uint32_t b = 0; b < 8; ++b)
            v = (v >> 1) ^ ((v & 1) ? 0x82F63B78u : 0);
        table[i] = v;
    }
    uint32_t crc = 0xFFFFFFFFu;
    while (size--)
        crc = (crc >> 8) ^ table[(crc ^ *p++) & 255];
    return crc ^ 0xFFFFFFFFu;
}
static int guarded_kernel(const uint8_t *p, uint32_t size)
{
    static const uint8_t tag[] = {0xEB, 8, 'M','V','A','T','V','1','G','2'};
    if (size < sizeof(tag))
        return 0;
    for (uint32_t i = 0; i < sizeof(tag); ++i)
        if (p[i] != tag[i] && !(i == sizeof(tag)-1 && p[i] == '1'))
            return 0;
    return 1;
}
static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* probe entry.S calls probe_main; this is the alternative link target.
 * Never start an ordinary BIOS kernel, even if its archive is valid.
 */
void probe_main(uint32_t address)
{
    struct atv_boot_info info;
    struct atv_console con;
    uint32_t span, cr0;
    if ((address & 3u) || !atv_ram_range(address, ATV_BOOTARGS_BYTES) ||
        !atv_decode_bootargs((const uint8_t *)(uintptr_t)address,
                             ATV_BOOTARGS_BYTES, &info) ||
        !atv_video_span(&info.video, &span) ||
        !atv_console_init(&con, &info.video,
                          (volatile uint32_t *)(uintptr_t)info.video.base, span))
        return;
    atv_console_clear(&con);
    atv_console_write(&con, "MELLIVORA/OS - APPLE TV 1\nGUARDED KERNEL HANDOFF\n");
    __asm__ volatile ("mov %%cr0,%0" : "=r"(cr0));
    if ((cr0 & 0x80000001u) != 1) {
        atv_console_write(&con, "REFUSED: NEED FLAT PROTECTED MODE WITHOUT PAGING\n");
        return;
    }
    uint32_t ksize = (uint32_t)((uintptr_t)atv_payload_kernel_end -
                                (uintptr_t)atv_payload_kernel);
    uint32_t asize = (uint32_t)((uintptr_t)atv_payload_archive_end -
                                (uintptr_t)atv_payload_archive);
    if (!ksize || ksize > ATV_KERNEL_MAX || asize < 12 || asize > ATV_ARC_MAX ||
        !guarded_kernel(atv_payload_kernel, ksize) ||
        read32(atv_payload_archive) != 0x5241564Du ||
        crc32c(atv_payload_kernel, ksize) != atv_payload_crc[0] ||
        crc32c(atv_payload_archive, asize) != atv_payload_crc[1]) {
        atv_console_write(&con, "REFUSED: PAYLOAD TAG OR CRC\n");
        return;
    }
    if (!atv_map_metadata_valid(&info)) {
        atv_console_write(&con, "REFUSED: EFI MAP METADATA\n");
        return;
    }
    enum atv_plan_result result = atv_plan_build(&info, address,
        (uint32_t)(uintptr_t)atv_image_end, ksize, asize,
        (const uint8_t *)(uintptr_t)info.map_addr, info.map_bytes, &plan);
    if (result != ATV_PLAN_OK) {
        atv_console_write(&con, "REFUSED: MEMORY PLAN CODE ");
        atv_console_uint(&con, result);
        atv_console_putc(&con, '\n');
        return;
    }

    uint32_t base = plan.scratch;
    uint32_t thunk_size = (uint32_t)((uintptr_t)atv_thunk_end -
                                     (uintptr_t)atv_thunk_start);
    uint32_t gdt_off = (uint32_t)((uintptr_t)atv_thunk_gdt -
                                  (uintptr_t)atv_thunk_start);
    if (!thunk_size || thunk_size > 0x400 || gdt_off > thunk_size ||
        thunk_size - gdt_off < 24 ||
        plan.count * sizeof(struct atv_e820) > 0x3000) {
        atv_console_write(&con, "REFUSED: THUNK OR E820 SIZE\n");
        return;
    }
    struct atv_handoff_info boot = {
        .drive = 0, .map_count = plan.count, .map_ptr = base + ATV_E820_OFFSET,
        .live = 1, .archive_base = ATV_ARC_BASE, .archive_size = asize,
        .root_base = ATV_ROOT_BASE, .root_sectors = ATV_ROOT_SECTORS,
        .kernel_size = ksize, .boot_mode = 0, .archive_header = 0x5241564Du,
        .platform = ATV_PLATFORM, .fb_base = info.video.base,
        .fb_pitch = info.video.pitch, .fb_width = info.video.width,
        .fb_height = info.video.height, .fb_depth = info.video.depth,
        .ack = 0, .scratch_base = base, .scratch_size = plan.scratch_size,
    };
    struct atv_transfer transfer = {
        .kernel_src = base + ATV_SCRATCH_META, .kernel_size = ksize,
        .archive_src = base + ATV_SCRATCH_META + ksize, .archive_size = asize,
        .info_src = base + 0x800, .info_size = sizeof(boot),
        .stack_top = base + ATV_SCRATCH_META,
        .gdt_limit = 23, .gdt_base = base + gdt_off,
    };
    copy_bytes(base, atv_thunk_start, thunk_size);
    copy_bytes(base + 0x400, &transfer, sizeof(transfer));
    copy_bytes(base + 0x800, &boot, sizeof(boot));
    copy_bytes(base + ATV_E820_OFFSET, plan.e820,
               plan.count * sizeof(struct atv_e820));
    copy_bytes(transfer.kernel_src, atv_payload_kernel, ksize);
    copy_bytes(transfer.archive_src, atv_payload_archive, asize);
    atv_console_write(&con, "SCRATCH: ");
    atv_console_hex(&con, base);
    atv_console_write(&con, "\nE820 ENTRIES: ");
    atv_console_uint(&con, plan.count);
    atv_console_write(&con, "\nTRANSFERRING TO GUARDED KERNEL\n");
    atv_enter_relocated(base, base + 0x400);
}
