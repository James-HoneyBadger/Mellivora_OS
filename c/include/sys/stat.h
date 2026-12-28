/* POSIX type bits derived from the kernel metadata; the kernel wire record remains 12 bytes. Permission bits are not reported. */
#ifndef ESYS_STAT_H
#define ESYS_STAT_H

#include <mv/types.h>
#include <sys/types.h>

struct stat {
    u32 st_size;        /* bytes */
    u32 st_type;        /* FTYPE_* from the filesystem */
    u32 st_mtime;       /* native modification timestamp */
    mode_t st_mode;     /* type bits only; permissions unavailable */
};

#define MV_FT_TEXT   1
#define MV_FT_DIR    2
#define MV_FT_EXEC   3
#define MV_FT_BATCH  4
#define MV_FT_LINK   5

#define S_IFMT  0170000
#define S_IFREG 0100000
#define S_IFDIR 0040000
#define S_IFLNK 0120000
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)

int stat(const char *path, struct stat *buf);
int fstat(int fd, struct stat *buf);
int mkdir(const char *path, unsigned mode);
int chmod(const char *path, unsigned mode);

#endif /* ESYS_STAT_H */
