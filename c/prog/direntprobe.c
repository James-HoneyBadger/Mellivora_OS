#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
int main(void) {
    char before[512], after[512], first[253];
    if(!getcwd(before,sizeof before)) return 1;
    DIR *a=opendir("/bin"), *b=opendir("/games");
    if(!a || !b) { puts("DIRENT_OPEN_FAIL"); return 2; }
    struct dirent *e=readdir(a);
    if(!e || !e->d_name[0]) { puts("DIRENT_FIRST_FAIL"); return 3; }
    strcpy(first,e->d_name);
    (void)readdir(b);
    rewinddir(a);
    e=readdir(a);
    if(!e || strcmp(first,e->d_name)) {puts("DIRENT_CURSOR_FAIL");return 4;}
    int count=1, seen=!strcmp(e->d_name,"direntprobe");
    errno=0;
    while((e=readdir(a)) && count<500) {++count; if(!strcmp(e->d_name,"direntprobe")) seen=1;}
    if(errno || !seen || count>=500) {puts("DIRENT_CONTENT_FAIL");return 5;}
    closedir(a); closedir(b);
    a=opendir("/bin/../games"); if(!a){puts("DIRENT_PARENT_FAIL");return 6;} closedir(a);
    a=opendir("/bin/direntprobe"); if(a){closedir(a);return 7;}
    if(!mkdir("/__dirent_qa",0755)) {
        a=opendir("/__dirent_qa");
        errno=0;
        if(!a || readdir(a) || errno) {puts("DIRENT_EMPTY_FAIL");return 8;}
        closedir(a); if(rmdir("/__dirent_qa")){puts("DIRENT_RMDIR_FAIL");return 11;}
    } else {printf("DIRENT_MKDIR_FAIL errno=%d\n",errno);return 9;}
    if(!getcwd(after,sizeof after)||strcmp(before,after)){puts("DIRENT_CWD_FAIL");return 10;}
    puts("GNU_DIRENT_NATIVE_OK");return 0;
}
