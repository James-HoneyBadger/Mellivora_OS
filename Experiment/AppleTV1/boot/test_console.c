/* SPDX-License-Identifier: GPL-3.0-only */
#include "probe.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put32(uint8_t *raw, size_t at, uint32_t value)
{
    for (size_t n = 0; n < 4; ++n)
        raw[at + n] = (uint8_t)(value >> (n * 8));
}

static struct atv_video test_video(void)
{
    return (struct atv_video){0xC0000000, 2, 128 * 4, 120, 80, 32};
}

static void test_args(void)
{
    uint8_t raw[ATV_BOOTARGS_MIN] = {0};
    struct atv_boot_info info;
    raw[0] = 4;
    raw[2] = 1;
    raw[1096] = 32;
    put32(raw, 1028, 0x200000);
    put32(raw, 1032, 480);
    put32(raw, 1036, 48);
    put32(raw, 1040, 1);
    put32(raw, 1044, 0xC0000000);
    put32(raw, 1048, 2);
    put32(raw, 1052, 128 * 4);
    put32(raw, 1056, 120);
    put32(raw, 1060, 80);
    put32(raw, 1064, 32);
    put32(raw, 1076, 0x100000);
    put32(raw, 1080, 0x6000);
    assert(atv_decode_bootargs(raw, sizeof(raw), &info));
    assert(info.revision == 4 && info.version == 1);
    assert(info.video.base == 0xC0000000 && info.video.pitch == 512);
    assert(info.video.width == 120 && info.video.height == 80);
    assert(info.kernel_addr == 0x100000 && info.kernel_bytes == 0x6000);
    assert(atv_map_metadata_valid(&info));
    assert(!atv_decode_bootargs(raw, sizeof(raw) - 1, &info));
    raw[1096] = 64;
    assert(!atv_decode_bootargs(raw, sizeof(raw), &info));
    raw[1096] = 32;
    raw[2] = 2;
    assert(!atv_decode_bootargs(raw, sizeof(raw), &info));
    raw[2] = 1;
    raw[0] = 3;
    assert(!atv_decode_bootargs(raw, sizeof(raw), &info));
    info.map_stride = 0;
    assert(!atv_map_metadata_valid(&info));
    info.map_stride = 48;
    info.map_bytes = 481;
    assert(!atv_map_metadata_valid(&info));
    info.map_bytes = 480;
    info.map_addr = 0x0FFFFF00;
    assert(!atv_map_metadata_valid(&info));
    assert(!atv_ram_range(0, 4096));
    assert(!atv_ram_range(4096, 0));
    assert(!atv_ram_range(0x0FFFFFF0, 32));
    assert(atv_ram_range(0x0FFFF000, 4096));
}

static void test_geometry(void)
{
    struct atv_video v = test_video();
    uint32_t span;
    assert(atv_video_span(&v, &span) && span == 512 * 80);
    v.pitch = 0;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.pitch = 119 * 4;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.pitch = 513;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.base = 0x00100000;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.base = 0xFFFFF000;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.depth = 16;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.display = 0;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.width = UINT32_MAX;
    assert(!atv_video_span(&v, &span));
    v = test_video();
    v.pitch = 65536;
    v.height = 2160;
    assert(!atv_video_span(&v, &span));
}

#define GUARD 0xDEADC0DEu
static uint32_t pixel(const struct atv_console *c, uint32_t x, uint32_t y)
{
    return c->pixels[y * c->stride + x];
}

static void assert_guards(const struct atv_console *c, uint32_t *buf)
{
    assert(buf[0] == GUARD);
    assert(buf[c->stride * c->height + 1] == GUARD);
    for (uint32_t y = 0; y < c->height; ++y)
        for (uint32_t x = c->width; x < c->stride; ++x)
            assert(pixel(c, x, y) == GUARD);
}

static void test_console(void)
{
    struct atv_video v = test_video();
    struct atv_console c;
    size_t count = v.pitch / 4 * v.height;
    uint32_t *buf = malloc((count + 2) * sizeof(*buf));
    assert(buf);
    for (size_t i = 0; i < count + 2; ++i)
        buf[i] = GUARD;

    assert(!atv_console_init(&c, &v, buf + 1, count * 4 - 1));
    atv_console_clear(&c);
    assert(buf[1] == GUARD);
    assert(atv_console_init(&c, &v, buf + 1, count * 4));
    atv_console_clear(&c);
    assert(pixel(&c, 0, 0) == c.bg);
    assert_guards(&c, buf);

    atv_console_putc(&c, 'a');
    assert(c.col == 1 && c.row == 0);
    assert(pixel(&c, c.x, c.y) == c.bg);
    assert(pixel(&c, c.x + 2, c.y) == c.fg);
    atv_console_putc(&c, '\b');
    assert(c.col == 0 && pixel(&c, c.x + 2, c.y) == c.bg);
    atv_console_putc(&c, '\b');
    assert(c.col == 0);
    for (uint32_t i = 0; i < c.cols; ++i)
        atv_console_putc(&c, 'X');
    assert(c.col == c.cols && c.row == 0);
    atv_console_putc(&c, 'A');
    assert(c.col == 1 && c.row == 1);
    assert(pixel(&c, c.x + 2, c.y + ATV_CELL_H) == c.fg);
    for (uint32_t i = 0; i < c.rows - 1; ++i)
        atv_console_putc(&c, '\n');
    assert(c.row == c.rows - 1 && c.col == 0);
    assert(pixel(&c, c.x + 2, c.y) == c.fg); /* former row 1 moved up */
    assert(pixel(&c, c.x + 2, c.y + (c.rows - 1) * ATV_CELL_H) == c.bg);
    atv_console_write(&c, "MELLIVORA/OS\nEFI OK\r12");
    atv_console_hex(&c, 0xC0000000);
    atv_console_uint(&c, UINT32_MAX);
    assert_guards(&c, buf);
    free(buf);
}

static void test_full_modes(void)
{
    const uint32_t dimensions[][2] = {{720, 480}, {1280, 720}, {64, 20}};
    for (size_t i = 0; i < sizeof(dimensions) / sizeof(dimensions[0]); ++i) {
        struct atv_video v = test_video();
        v.width = dimensions[i][0];
        v.height = dimensions[i][1];
        v.pitch = (v.width + 8) * 4;
        struct atv_console c;
        size_t count = v.pitch / 4 * v.height;
        uint32_t *buf = malloc((count + 2) * sizeof(*buf));
        assert(buf);
        for (size_t j = 0; j < count + 2; ++j)
            buf[j] = GUARD;
        assert(atv_console_init(&c, &v, buf + 1, count * 4));
        if (i < 2) {
            struct atv_boot_info info = {0};
            info.video = v;
            info.map_addr = 0x200000;
            info.map_bytes = 480;
            info.map_stride = 48;
            info.map_version = 1;
            assert(atv_probe_render(&info, 0x210000, buf + 1, count * 4));
            assert(pixel(&c, c.x, c.y) == c.fg); /* M in MELLIVORA/OS */
            assert(pixel(&c, c.x + 2, c.y + ATV_CELL_H) == c.fg); /* A */
            assert_guards(&c, buf);
        }
        atv_console_clear(&c);
        atv_console_write(&c, "MELLIVORA/OS\nAPPLE TV 1 - EFI ENTRY OK\n");
        for (uint32_t j = 0; j < c.rows + 2; ++j)
            atv_console_write(&c, "GFX OK\n");
        assert_guards(&c, buf);
        free(buf);
    }
}

int main(void)
{
    test_args();
    test_geometry();
    test_console();
    test_full_modes();
    puts("PASS: boot argument ABI, framebuffer bounds, glyphs, padding, wrap, scroll, 480p/720p");
    return 0;
}
