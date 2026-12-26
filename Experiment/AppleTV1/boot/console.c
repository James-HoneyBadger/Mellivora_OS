/* SPDX-License-Identifier: GPL-3.0-only */
#include "console.h"

/* Original 5x7 diagnostic glyphs, expanded 2x into a 12x16 pixel cell.
 * Uppercase, numbers, and a small punctuation set are enough for bring-up.
 */
static const uint8_t glyphs[36][7] = {
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14},
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17}, {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4}, {17,17,17,21,21,27,17}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
};

static uint8_t glyph(char ch, uint32_t row)
{
    if (row >= 7)
        return 0;
    if (ch >= 'a' && ch <= 'z')
        ch = (char)(ch - 'a' + 'A');
    if (ch >= '0' && ch <= '9')
        return glyphs[ch - '0'][row];
    if (ch >= 'A' && ch <= 'Z')
        return glyphs[10 + ch - 'A'][row];
    switch (ch) {
    case ' ': return 0;
    case '-': return row == 3 ? 31 : 0;
    case ':': return row == 2 || row == 5 ? 4 : 0;
    case '.': return row == 6 ? 4 : 0;
    case '/': return 1u << (row * 4u / 6u);
    case '=': return row == 2 || row == 4 ? 31 : 0;
    default: {
        static const uint8_t question[7] = {14,17,1,2,4,0,4};
        return question[row];
    }
    }
}

int atv_console_init(struct atv_console *c, const struct atv_video *v,
                     volatile uint32_t *pixels, size_t capacity)
{
    uint32_t span;
    if (!c)
        return 0;
    c->pixels = 0;
    if (!pixels || ((uintptr_t)pixels & 3u) || !atv_video_span(v, &span) ||
        capacity < span)
        return 0;
    c->width = v->width;
    c->height = v->height;
    c->stride = v->pitch / 4;
    /* A modest inset keeps the text visible on an overscanning TV. */
    c->x = v->width / 20;
    c->y = v->height / 20;
    c->cols = (v->width - 2 * c->x) / ATV_CELL_W;
    c->rows = (v->height - 2 * c->y) / ATV_CELL_H;
    if (!c->cols || !c->rows)
        return 0;
    c->col = c->row = 0;
    c->fg = 0x00E7F4F1u;
    c->bg = 0x00101D29u;
    c->pixels = pixels;
    return 1;
}

void atv_console_clear(struct atv_console *c)
{
    if (!c || !c->pixels)
        return;
    for (uint32_t y = 0; y < c->height; ++y)
        for (uint32_t x = 0; x < c->width; ++x)
            c->pixels[y * c->stride + x] = c->bg;
    c->col = c->row = 0;
}

static void cell(struct atv_console *c, uint32_t col, uint32_t row, char ch)
{
    uint32_t left = c->x + col * ATV_CELL_W;
    uint32_t top = c->y + row * ATV_CELL_H;
    for (uint32_t y = 0; y < ATV_CELL_H; ++y) {
        uint8_t bits = glyph(ch, y / 2);
        for (uint32_t x = 0; x < ATV_CELL_W; ++x) {
            uint32_t color = c->bg;
            if (x < 10 && (bits & (16u >> (x / 2))))
                color = c->fg;
            c->pixels[(top + y) * c->stride + left + x] = color;
        }
    }
}

static void next_line(struct atv_console *c)
{
    c->col = 0;
    if (++c->row < c->rows)
        return;
    uint32_t width = c->cols * ATV_CELL_W;
    uint32_t lines = (c->rows - 1) * ATV_CELL_H;
    /* Copy upwards in increasing order; source is always below destination.
     * Do not touch the pitch padding or margins.
     */
    for (uint32_t y = 0; y < lines; ++y)
        for (uint32_t x = 0; x < width; ++x)
            c->pixels[(c->y + y) * c->stride + c->x + x] =
                c->pixels[(c->y + y + ATV_CELL_H) * c->stride + c->x + x];
    --c->row;
    for (uint32_t x = 0; x < c->cols; ++x)
        cell(c, x, c->row, ' ');
}

void atv_console_putc(struct atv_console *c, char ch)
{
    if (!c || !c->pixels)
        return;
    if (ch == '\n') {
        next_line(c);
    } else if (ch == '\r') {
        c->col = 0;
    } else if (ch == '\b') {
        if (c->col)
            cell(c, --c->col, c->row, ' ');
    } else if ((unsigned char)ch >= 32) {
        if (c->col == c->cols)
            next_line(c);
        cell(c, c->col++, c->row, ch);
    }
}

void atv_console_write(struct atv_console *c, const char *s)
{
    while (s && *s)
        atv_console_putc(c, *s++);
}

void atv_console_hex(struct atv_console *c, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    atv_console_write(c, "0X");
    for (uint32_t shift = 32; shift; shift -= 4)
        atv_console_putc(c, digits[(value >> (shift - 4)) & 15]);
}

void atv_console_uint(struct atv_console *c, uint32_t value)
{
    char digits[10];
    uint32_t n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n)
        atv_console_putc(c, digits[--n]);
}
