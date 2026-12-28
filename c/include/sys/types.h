/* POSIX scalar types, centralized here; kernel wire types remain in mv/types.h. */
#ifndef ESYS_TYPES_H
#define ESYS_TYPES_H

#include <stddef.h>
#include <stdint.h>
#include <mv/types.h>

typedef i32 pid_t;
typedef u32 uid_t;
typedef u32 gid_t;
typedef i32 ssize_t;
typedef i32 off_t;
typedef u32 mode_t;

#endif /* ESYS_TYPES_H */
