/*
 * sys/types.h - the size types this kernel actually has
 *
 * The vendored libsodium sources include <sys/types.h> for size_t and ssize_t.
 * The freestanding C library already defines uid_t/gid_t/pid_t in <unistd.h>
 * and off_t is not used by libsodium, so this header supplies only ssize_t and
 * leaves the rest to the headers that own them.
 */
#ifndef ESYS_TYPES_H
#define ESYS_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef signed int ssize_t;

#endif /* ESYS_TYPES_H */
