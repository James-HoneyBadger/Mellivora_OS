/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ATV_CONSOLE_H
#define ATV_CONSOLE_H
#include "bootargs.h"

#define ATV_CELL_W 12u
#define ATV_CELL_H 16u

struct atv_console {
    volatile uint32_t *pixels;
    uint32_t width, height, stride, x, y, cols, rows, col, row, fg, bg;
};

/* Backing pointer is explicit so RAM-backed host tests can exercise the same
 * renderer without touching a real framebuffer. Capacity includes pitch.
 */
int atv_console_init(struct atv_console *c, const struct atv_video *video,
                     volatile uint32_t *pixels, size_t capacity);
uint8_t atv_glyph(char ch, uint32_t row);
void atv_console_clear(struct atv_console *c);
void atv_console_putc(struct atv_console *c, char ch);
void atv_console_write(struct atv_console *c, const char *s);
void atv_console_hex(struct atv_console *c, uint32_t value);
void atv_console_uint(struct atv_console *c, uint32_t value);
#endif
