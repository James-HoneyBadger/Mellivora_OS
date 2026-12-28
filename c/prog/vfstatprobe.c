#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
int main(void) {
    struct stat a,b;
    if (stat("/bin/vfstatprobe", &a)) {puts("VFSTAT_STAT_FAIL");return 1;}
    int fd=open("/bin/vfstatprobe",O_RDONLY);
    if(fd<0 || fstat(fd,&b) || a.st_size!=b.st_size) {puts("VFSTAT_FD_FAIL");return 2;}
    close(fd);
    if(!fstat(fd,&b)||!fstat(-1,&b)) {puts("VFSTAT_BADFD_FAIL");return 3;}
    puts("CORE_VFSTAT_OK");return 0;
}
