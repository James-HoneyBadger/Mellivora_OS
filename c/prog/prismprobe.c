#include <mv/prism.h>
#include <mv/syscall.h>
int main(void) {
    prism_reply r=prism_query();
    prism_window_req req={100,100,100,80,0,0};
    if (r.result!=PRISM_ABI_VERSION || r.status || r.b || r.c!=PRISM_MAX_WINDOWS ||
        (r.s & PRISM_CAPABILITIES)!=PRISM_CAPABILITIES) return 1;
    r=prism_pump();
    if (r.result!=-1 || r.status!=PRISM_ERR_NO_SESSION || r.b) return 2;
    r=prism_window_create(&req);
    if (r.result!=-1 || r.status!=PRISM_ERR_NO_SESSION) return 3;
    mv_print("PRISM_C_ABI_OK\n");
    return 0;
}
