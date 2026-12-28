#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <mv/syscall.h>

int main(void) {
    const char *path="/__openflagsqa17.txt";
    char buf[16];
    int fd=-1, created=0;
    const char *stage="preexist";
    if(access(path,F_OK)==0) goto fail;
    stage="create";
    fd=open(path,O_CREAT|O_TRUNC|O_RDWR,0644);
    if(fd<0) goto fail;
    created=1;
    stage="write-read";
    if(write(fd,"abc",3)!=3 || lseek(fd,0,SEEK_SET)!=0 ||
       read(fd,buf,3)!=3 || memcmp(buf,"abc",3)) goto fail;
    if(close(fd)<0) goto fail;
    fd=-1;
    stage="append";
    fd=open(path,O_WRONLY|O_APPEND);
    if(fd<0 || write(fd,"def",3)!=3) goto fail;
    if(close(fd)<0) goto fail;
    fd=-1;
    stage="verify-append";
    fd=open(path,O_RDONLY);
    if(fd<0 || read(fd,buf,sizeof buf)!=6 || memcmp(buf,"abcdef",6)) goto fail;
    if(close(fd)<0) goto fail;
    fd=-1;
    stage="truncate";
    fd=open(path,O_WRONLY|O_TRUNC);
    if(fd<0 || close(fd)<0) goto fail;
    fd=-1;
    stage="verify-truncate";
    fd=open(path,O_RDONLY);
    if(fd<0 || read(fd,buf,sizeof buf)!=0 || close(fd)<0) goto fail;
    fd=-1;
    stage="unlink";
    if(unlink(path)<0) goto fail;
    mv_print("CORE_OPEN_FLAGS_OK\n"); return 0;
fail:
    if(fd>=0) (void)close(fd);
    if(created) (void)unlink(path);
    mv_print("CORE_OPEN_FLAGS_FAIL: "); mv_print(stage); mv_print("\n"); return 1;
}
