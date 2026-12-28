/*
 * mv_hbfs_time.h - HBFS timestamp conversion for GNU Make
 *
 * Convert HBFS packed RTC timestamps to Unix epoch seconds.
 * HBFS uses a packed 32-bit value: bits 31..25 year (offset from 2000),
 * 24..21 month, 20..16 day, 15..11 hour, 10..5 minute, 4..0 seconds/2.
 * This converts to signed 32-bit Unix epoch seconds in UTC only.
 */

#ifndef MV_HBFS_TIME_H
#define MV_HBFS_TIME_H

#include "mv/types.h"

/*
 * Convert HBFS packed timestamp to Unix epoch seconds.
 *
 * @param packed: HBFS packed timestamp (from RTC)
 * @param out:    Pointer to output epoch seconds (signed 32-bit)
 * @return:      0 on success, -1 on failure (invalid input)
 */
static inline int mv_hbfs_leap(u32 y) {
    return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
}
static inline int mv_hbfs_epoch(u32 packed, i32 *out) {
    static const u8 month_days[12]={31,28,31,30,31,30,31,31,30,31,30,31};
    u32 y=2000+(packed>>25), m=(packed>>21)&15, d=(packed>>16)&31;
    u32 h=(packed>>11)&31, min=(packed>>5)&63, sec=(packed&31)*2;
    u32 days=0, i, lim;
    i64 epoch;
    if (!out || y>2038 || m<1 || m>12 || d<1 || h>23 || min>59 || sec>59) return -1;
    lim=month_days[m-1]+(m==2 && mv_hbfs_leap(y));
    if (d>lim) return -1;
    for (i=1970;i<y;++i) days+=365+mv_hbfs_leap(i);
    for (i=1;i<m;++i) days+=month_days[i-1]+(i==2 && mv_hbfs_leap(y));
    days+=d-1;
    epoch=(i64)days*86400+h*3600+min*60+sec;
    if (epoch>2147483647LL) return -1;
    *out=(i32)epoch;
    return 0;
}

#endif /* MV_HBFS_TIME_H */
