/*
 * console.h - native console adapter for GNU nano
 *
 * This implements a minimal terminal adapter for the native MV console,
 * supporting only the basic operations needed by nano 8.4.
 *
 * The VGA console is fixed at 80x25 characters.
 * No serial support, no cursor query, no resize, no raw mode.
 */
#ifndef MV_CONSOLE_H
#define MV_CONSOLE_H

#include <mv/types.h>
#include <mv/syscall.h>

/* Fixed geometry of VGA console */
#define MV_CONSOLE_WIDTH  80
#define MV_CONSOLE_HEIGHT 25

/* Console colors - only the low byte is used */
#define MV_COLOR_BLACK        0x00
#define MV_COLOR_BLUE         0x01
#define MV_COLOR_GREEN        0x02
#define MV_COLOR_CYAN         0x03
#define MV_COLOR_RED          0x04
#define MV_COLOR_MAGENTA      0x05
#define MV_COLOR_BROWN        0x06
#define MV_COLOR_LIGHTGRAY    0x07
#define MV_COLOR_DARKGRAY     0x08
#define MV_COLOR_LIGHTBLUE    0x09
#define MV_COLOR_LIGHTGREEN   0x0A
#define MV_COLOR_LIGHTCYAN    0x0B
#define MV_COLOR_LIGHTRED     0x0C
#define MV_COLOR_LIGHTMAGENTA 0x0D
#define MV_COLOR_YELLOW       0x0E
#define MV_COLOR_WHITE        0x0F

/* Nonblocking read returns -1 when no character is available. */
static inline i32 mv_console_getchar(void) { return mv_syscall(SYS_GETCHAR,0,0,0,0,0); }
static inline i32 mv_console_read_key(void) {
    i32 ch=mv_syscall(SYS_READ_KEY,0,0,0,0,0);
    return ch > 0 ? ch : -1;
}
static inline i32 mv_console_set_cursor(u32 x,u32 y) {
    if (x >= MV_CONSOLE_WIDTH || y >= MV_CONSOLE_HEIGHT) return -1;
    return mv_syscall(SYS_SETCURSOR,x,y,0,0,0);
}
static inline i32 mv_console_clear(void) { return mv_syscall(SYS_CLEAR,0,0,0,0,0); }
static inline i32 mv_console_set_color(u32 attr) { return mv_syscall(SYS_SETCOLOR,attr & 0xff,0,0,0,0); }
static inline i32 mv_console_putchar(char ch) { return mv_syscall(SYS_PUTCHAR,(u8)ch,0,0,0,0); }
#endif
