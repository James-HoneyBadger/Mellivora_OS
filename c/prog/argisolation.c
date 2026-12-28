#include <mv/syscall.h>
#include <string.h>

int main(void) {
    char first[512], next[512];
    i32 n = mv_getargs(first, sizeof first);
    if (n <= 0 || n >= 512 || first[n] != 0) goto fail;
    mv_print("CORE_ARG_ISOLATION_START: ");
    mv_print(first);
    mv_print("\n");
    for (int i = 0; i < 16; ++i) {
        mv_syscall(SYS_SLEEP, 50, 0, 0, 0, 0);
        i32 m = mv_getargs(next, sizeof next);
        if (m != n || next[m] != 0 || memcmp(first, next, (u32)n) != 0) goto fail;
    }
    mv_print("CORE_ARG_ISOLATION_OK: ");
    mv_print(first);
    mv_print("\n");
    return 0;
fail:
    mv_print("CORE_ARG_ISOLATION_FAIL\n");
    return 1;
}
