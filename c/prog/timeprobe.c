#include <sys/time.h>
#include <time.h>
int main(void) {
    struct timeval tv;
    int nonnull_tz=0;
    time_t before=time(NULL);
    if (gettimeofday(&tv,NULL) || tv.tv_usec || tv.tv_sec < before-1 ||
        tv.tv_sec > time(NULL)+1) return 1;
    if (gettimeofday(NULL,NULL) != -1 || errno != EFAULT) return 2;
    if (gettimeofday(&tv,&nonnull_tz) != -1 || errno != EINVAL) return 3;
    mv_print("MV_TIME_PROBE_OK\n");
    return 0;
}
