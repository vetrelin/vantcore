#include "kstring.h"

void *memcpy(void *restrict dst, const void *restrict src, size_t len)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (len--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int value, size_t len)
{
    unsigned char *p = dst;
    while (len--) *p++ = (unsigned char)value;
    return dst;
}
