/*
 * mv_row.h - native console row writer for GNU nano
 *
 * This header-only file provides a static inline function to write a row of
 * text to the native MV console at a specified position.
 */

#ifndef MV_NANO_ROW_H
#define MV_NANO_ROW_H
#include <mv/console.h>
#include <stddef.h>

static inline int mv_console_write_row(u32 x, u32 y, const char *text, u32 len)
{
	/* Refuse null with nonzero len */
	if (text == NULL && len > 0)
		return -1;

	/* Refuse invalid position */
	if (x >= MV_CONSOLE_WIDTH || y >= MV_CONSOLE_HEIGHT)
		return -1;

	/* Refuse len > 80-x */
	if (len > MV_CONSOLE_WIDTH - x)
		return -1;

	/* Refuse control/nonprintable ASCII bytes */
	for (u32 i = 0; i < len; i++) {
		u8 ch = (u8)text[i];
		if (ch < 32 || ch > 126)
			return -1;
	}

	/* Refuse writing to the last cell of the last row (would scroll) */
	if (len && y == MV_CONSOLE_HEIGHT - 1 && x + len >= MV_CONSOLE_WIDTH)
		return -1;

	/* Write each character */
	for (u32 i = 0; i < len; i++) {
		/* Set cursor to exact cell */
		if (mv_console_set_cursor(x + i, y) < 0)
			return -1;
		/* Put the character */
		if (mv_console_putchar(text[i]) < 0)
			return -1;
	}

	return 0;
}

#endif
