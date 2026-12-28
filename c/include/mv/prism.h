/*
 * prism.h - HB Prism client ABI (C header)
 *
 * This header exposes the Prism v1 C ABI for the SYS_PRISM syscall.
 * It implements a C wrapper around the assembly functions in lib/prism.inc.
 *
 * The kernel's SYS_PRISM syscall uses all six registers (EAX, EBX, ECX, EDX, ESI, EDI)
 * and requires explicit clobber lists with GCC extended asm. This header provides
 * wrappers using +a,+b,+c,+d,+S,+D constraints for register inputs/outputs.
 *
 * All structures use exact 32-bit offsets and _Static_assert sizes.
 */
#ifndef MV_PRISM_H
#define MV_PRISM_H

#include <mv/types.h>
#include <mv/syscall_numbers.h>

/* Prism v1 ABI version */
#define PRISM_ABI_VERSION 1

/* Operation codes for SYS_PRISM */
#define PRISM_OP_QUERY          0
#define PRISM_OP_SESSION_START  1
#define PRISM_OP_SESSION_STOP   2
#define PRISM_OP_SESSION_STATS  3
#define PRISM_OP_WINDOW_CREATE  4
#define PRISM_OP_WINDOW_DESTROY 5
#define PRISM_OP_WINDOW_INFO    6
#define PRISM_OP_WINDOW_FILL    7
#define PRISM_OP_WINDOW_TEXT    8
#define PRISM_OP_PUMP           9

/* Error codes */
#define PRISM_ERR_OK            0
#define PRISM_ERR_NOT_SUPPORTED 1
#define PRISM_ERR_NO_SESSION    2
#define PRISM_ERR_SESSION_ACTIVE 3
#define PRISM_ERR_NOT_OWNER     4
#define PRISM_ERR_BAD_PARAM     5
#define PRISM_ERR_NO_WINDOW     6
#define PRISM_ERR_NO_MEMORY     7
#define PRISM_ERR_NO_DISPLAY    8

/* Capabilities */
#define PRISM_CAP_SESSION       1
#define PRISM_CAP_WINDOWS       2
#define PRISM_CAP_WINDOW_FILL   4
#define PRISM_CAP_WINDOW_TEXT   8
#define PRISM_CAP_COMPOSITE     16
#define PRISM_CAP_POINTER       32
#define PRISM_CAPABILITIES      (PRISM_CAP_SESSION | PRISM_CAP_WINDOWS | \
                                 PRISM_CAP_WINDOW_FILL | PRISM_CAP_WINDOW_TEXT | \
                                 PRISM_CAP_COMPOSITE | PRISM_CAP_POINTER)

/* Limits */
#define PRISM_MAX_WINDOWS   4
#define PRISM_MIN_WINDOW_W  64
#define PRISM_MIN_WINDOW_H  48
#define PRISM_MAX_WINDOW_W  640
#define PRISM_MAX_WINDOW_H  480
#define PRISM_MAX_WINDOW_PAGES 1024
#define PRISM_MAX_TITLE     31
#define PRISM_TITLE_BUF     32
#define PRISM_MAX_TEXT      128
#define PRISM_TITLE_H       18
#define PRISM_MIN_MODE_W    320
#define PRISM_MAX_MODE_W    1024
#define PRISM_MIN_MODE_H    200
#define PRISM_MAX_MODE_H    768

/* Structures with exact 32-bit offsets and _Static_assert sizes */
typedef struct {
    u32 width;      /* 320..1024 */
    u32 height;     /* 200..768 */
    u32 bpp;        /* must be 32 */
    u32 flags;      /* must be 0 */
} __attribute__((packed)) prism_mode;

MV_STATIC_ASSERT(sizeof(prism_mode) == 16, prism_mode_size);

typedef struct {
    u32 x;          /* content origin; 1 <= x, x + w <= screen_width - 1 */
    u32 y;          /* content origin; y >= PRISM_TITLE_H + 1, y + h <= screen_height - 1 */
    u32 w;          /* 64..640 */
    u32 h;          /* 48..480 */
    u32 title_ptr;  /* 0 or user NUL-terminated string, truncated to 31 characters */
    u32 flags;      /* must be 0 */
} __attribute__((packed)) prism_window_req;

MV_STATIC_ASSERT(sizeof(prism_window_req) == 24, prism_window_req_size);

typedef struct {
    u32 wid;        /* window id */
    u32 x;          /* content origin */
    u32 y;          /* content origin */
    u32 w;          /* width */
    u32 h;          /* height */
    u32 colour;     /* 0x00RRGGBB */
} __attribute__((packed)) prism_fill_req;

MV_STATIC_ASSERT(sizeof(prism_fill_req) == 24, prism_fill_req_size);

typedef struct {
    u32 wid;        /* window id */
    u32 x;          /* content origin */
    u32 y;          /* content origin */
    u32 len;        /* 1..128 */
    u32 str_ptr;    /* user string pointer */
    u32 colour;     /* 0x00RRGGBB */
} __attribute__((packed)) prism_text_req;

MV_STATIC_ASSERT(sizeof(prism_text_req) == 24, prism_text_req_size);

typedef struct {
    u32 x;
    u32 y;
    u32 w;
    u32 h;
    u32 owner;      /* process id */
    u32 flags;      /* 1 = active */
    char title[32]; /* NUL-padded */
    u32 reserved[2];/* zero */
} __attribute__((packed)) prism_window_info;

MV_STATIC_ASSERT(sizeof(prism_window_info) == 64, prism_window_info_size);

/* All registers are read/write operands; no assumptions about preserved registers. */
typedef struct { i32 result; u32 b,c,status,s,d; } prism_reply;
static inline prism_reply prism_call(u32 op,u32 arg1,u32 arg2) {
    u32 a=SYS_PRISM,b=op,c=arg1,d=arg2,s=0,di=0;
    __asm__ volatile("int $0x80" : "+a"(a),"+b"(b),"+c"(c),"+d"(d),"+S"(s),"+D"(di) : : "cc","memory");
    return (prism_reply){(i32)a,b,c,d,s,di};
}
static inline prism_reply prism_query(void) { return prism_call(PRISM_OP_QUERY,0,0); }
static inline prism_reply prism_session_start(const prism_mode *m) { return prism_call(PRISM_OP_SESSION_START,(u32)m,0); }
static inline prism_reply prism_session_stop(void) { return prism_call(PRISM_OP_SESSION_STOP,0,0); }
static inline prism_reply prism_session_stats(void) { return prism_call(PRISM_OP_SESSION_STATS,0,0); }
static inline prism_reply prism_window_create(const prism_window_req *r) { return prism_call(PRISM_OP_WINDOW_CREATE,(u32)r,0); }
static inline prism_reply prism_window_destroy(u32 id) { return prism_call(PRISM_OP_WINDOW_DESTROY,id,0); }
static inline prism_reply prism_get_window_info(u32 id,prism_window_info *info) { return prism_call(PRISM_OP_WINDOW_INFO,id,(u32)info); }
static inline prism_reply prism_window_fill(const prism_fill_req *r) { return prism_call(PRISM_OP_WINDOW_FILL,(u32)r,0); }
static inline prism_reply prism_window_text(const prism_text_req *r) { return prism_call(PRISM_OP_WINDOW_TEXT,(u32)r,0); }
static inline prism_reply prism_pump(void) { return prism_call(PRISM_OP_PUMP,0,0); }
#endif
