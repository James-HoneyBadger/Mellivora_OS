#ifndef E_DIRENT_H
#define E_DIRENT_H
#include <limits.h>
typedef struct mv_DIR DIR;
/* HBFS exposes names and types, not POSIX inode numbers. */
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define DT_LNK 10
struct dirent { unsigned char d_type; char d_name[NAME_MAX + 1]; };
DIR *opendir(const char *name);
struct dirent *readdir(DIR *dir);
int closedir(DIR *dir);
void rewinddir(DIR *dir);
#endif
