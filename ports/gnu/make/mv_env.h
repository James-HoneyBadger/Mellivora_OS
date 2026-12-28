#ifndef MV_ENV_H
#define MV_ENV_H
#include <mv/syscall.h>

/* Caller-owned snapshot, 32 native 128-byte NAME=VALUE slots. Not atomic
 * across concurrent environment changes. No mutation or allocation. */
static inline int mv_env_entry_valid(const char entry[128]) {
    int equals = 0;
    if (!entry[0] || entry[0] == '=') return 0;
    for (u32 i=0; i<128; ++i) {
        if (!entry[i]) return equals;
        if (entry[i]=='=') equals=1;
    }
    return 0;
}
static inline int mv_getenv_snapshot(char storage[32][128], char *envp[33]) {
    int count=0;
    if (!storage || !envp) return -1;
    for (u32 i=0; i<32; ++i) {
        if (mv_syscall(SYS_GETENV_SLOT,i,(u32)storage[i],0,0,0)!=0) continue;
        if (mv_env_entry_valid(storage[i])) envp[count++]=storage[i];
    }
    envp[count]=NULL;
    return count;
}
#endif
