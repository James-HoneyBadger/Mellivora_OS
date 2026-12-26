/* SPDX-License-Identifier: GPL-3.0-only */
#include <stddef.h>

void *memset(void *dest, int value, size_t n)
{
    unsigned char *p = dest;
    while (n--) *p++ = (unsigned char)value;
    return dest;
}

void *memcpy(void *destination, const void *source, size_t n)
{
    unsigned char *d=destination;
    const unsigned char *s=source;
    while(n--) *d++=*s++;
    return destination;
}
