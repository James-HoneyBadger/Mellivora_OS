#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mv/syscall.h>
static int mv_dir_next(const char *path,unsigned ordinal,char *name,unsigned capacity)
{
    int rc=mv_syscall(SYS_READDIR_PATH,(u32)path,ordinal,(u32)name,capacity,strlen(path)+1);
    if(rc<0) { errno=EIO; return -1; }
    return rc;
}
struct mv_DIR {
    unsigned ordinal;
    int ended;
    char path[PATH_MAX];
    struct dirent entry;
};
DIR *opendir(const char *name)
{
    if (!name || !*name) { errno = EINVAL; return NULL; }
    DIR *d = malloc(sizeof *d);
    if (!d) { errno = ENOMEM; return NULL; }
    d->ordinal = 0; d->ended = 0;
    unsigned len = 0, n = strlen(name);
    if (*name != '/') {
        if (!getcwd(d->path, sizeof d->path)) { free(d); return NULL; }
        len = strlen(d->path);
        if (!len || len + 1 >= sizeof d->path) { errno = ERANGE; free(d); return NULL; }
        if (d->path[len-1] != '/') d->path[len++] = '/';
    }
    if (n >= sizeof d->path - len) { errno = ERANGE; free(d); return NULL; }
    memcpy(d->path + len, name, n + 1);
    /* An empty directory is a successful open. A nonexistent one is not. */
    int rc = mv_dir_next(d->path, 0, d->entry.d_name, sizeof d->entry.d_name);
    if (rc < 0) { free(d); return NULL; }
    return d;
}
struct dirent *readdir(DIR *d)
{
    if (!d) { errno = EINVAL; return NULL; }
    if (d->ended) return NULL;
    int rc = mv_dir_next(d->path, d->ordinal, d->entry.d_name, sizeof d->entry.d_name);
    if (rc < 0) return NULL;
    if (!rc) { d->ended = 1; return NULL; }
    if (rc > 5 || !d->entry.d_name[0] ||
        !memchr(d->entry.d_name, 0, sizeof d->entry.d_name)) { errno = EIO; return NULL; }
    d->entry.d_type = rc == 2 ? DT_DIR : rc == 5 ? DT_LNK : DT_REG;
    ++d->ordinal;
    return &d->entry;
}
int closedir(DIR *d)
{
    if (!d) { errno = EINVAL; return -1; }
    free(d); return 0;
}
void rewinddir(DIR *d)
{
    if (d) { d->ordinal = 0; d->ended = 0; }
}
