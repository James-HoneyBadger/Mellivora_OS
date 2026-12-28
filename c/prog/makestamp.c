/* Only run on a disposable QA image: exclusive creation is not yet supported. */
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include "../../ports/gnu/make/mv_hbfs_time.h"
int main(void) {
    const char *path="/makestamp.qa";
    struct stat st;
    i32 stamp;
    time_t now;
    int fd, rc=1;
    if (stat(path,&st)==0 || errno!=ENOENT) {
        puts("MAKESTAMP_REFUSE_EXISTING_OR_UNKNOWN"); return 1;
    }
    fd=open(path,O_CREAT|O_WRONLY,0);
    if (fd<0) { puts("MAKESTAMP_CREATE_FAIL"); return 2; }
    if (write(fd,"x",1)!=1) { close(fd); puts("MAKESTAMP_WRITE_FAIL"); goto done; }
    if (close(fd)!=0) { puts("MAKESTAMP_CLOSE_FAIL"); goto done; }
    if (stat(path,&st)!=0) { puts("MAKESTAMP_STAT_FAIL"); goto done; }
    if (mv_hbfs_epoch(st.st_mtime,&stamp)!=0) { printf("MAKESTAMP_INVALID %u\n",st.st_mtime); goto done; }
    now=time(NULL);
    if ((i64)now-stamp>4 || (i64)stamp-now>4) {
        printf("MAKESTAMP_MISMATCH %d %d\n",stamp,now); goto done;
    }
    rc=0;
done:
    if (unlink(path)!=0) { puts("MAKESTAMP_CLEANUP_FAIL"); return 3; }
    if (!rc) puts("MV_MAKE_STAMP_OK");
    return rc;
}
