#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <errno.h>
int main(void) {
    struct stat a = {0}, b = {0};
    if (stat("/bin", &a) || !S_ISDIR(a.st_mode)) { printf("STAT_FAIL_STAGE_1 errno=%d type=%u mode=%u\n", errno, a.st_type, a.st_mode); return 1; }
    if (stat("/bin/statprobe", &a) || !S_ISREG(a.st_mode)) { printf("STAT_FAIL_STAGE_2 errno=%d type=%u mode=%u\n", errno, a.st_type, a.st_mode); return 2; }
    int fd = open("/bin/statprobe", O_RDONLY);
    if (fd < 0) { printf("STAT_FAIL_STAGE_3 errno=%d type=%u mode=%u\n", errno, a.st_type, a.st_mode); return 3; }
    if (fstat(fd, &b) || b.st_size != a.st_size || !S_ISREG(b.st_mode)) { printf("STAT_FAIL_STAGE_4 errno=%d type=%u mode=%u\n", errno, a.st_type, a.st_mode); return 4; }
    close(fd);
    if (stat("/__no_statprobe_file", &a) == 0 || fstat(-1, &b) == 0) { printf("STAT_FAIL_STAGE_5 errno=%d type=%u mode=%u\n", errno, a.st_type, a.st_mode); return 5; }
    puts("GNU_STAT_MODE_OK");
    return 0;
}
