#include <mv/syscall.h>
#include <string.h>
#include "../../ports/gnu/make/mv_env.h"
static char slots[32][128];
static char *envp[33];
int main(void) {
    char bad[128];
    memset(bad,'x',sizeof bad); bad[1]='=';
    if (mv_env_entry_valid(bad)) return 1;
    bad[127]=0;
    if (!mv_env_entry_valid(bad) || mv_getenv_snapshot(NULL,envp)!=-1) return 1;
    int n=mv_getenv_snapshot(slots,envp), found=0;
    if (n<0 || n>32 || envp[n]) return 1;
    for(int i=0;i<n;++i) {
        if (!mv_env_entry_valid(envp[i])) return 1;
        if (!strcmp(envp[i],"HBQA_ENV=verified")) found=1;
    }
    if (!found) { mv_print("GNU_ENV_FAIL\n"); return 1; }
    mv_print("GNU_ENV_OK\n");
    return 0;
}
