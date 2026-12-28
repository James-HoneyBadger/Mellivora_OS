/* Native RTC wall time, second resolution; timezone arguments unsupported. */
#ifndef E_SYS_TIME_H
#define E_SYS_TIME_H
#include <mv/types.h>
#include <mv/syscall.h>
#include <errno.h>
struct timeval { i32 tv_sec; i32 tv_usec; };
MV_STATIC_ASSERT(sizeof(struct timeval)==8,timeval_abi);
static inline int gettimeofday(struct timeval *tv, void *tz) {
    if (!tv) { errno=EFAULT; return -1; }
    if (tz) { errno=EINVAL; return -1; }
    if (mv_syscall(SYS_GETTIMEOFDAY,(u32)tv,0,0,0,0) != 0) { errno=EFAULT; return -1; }
    return 0;
}
#endif
