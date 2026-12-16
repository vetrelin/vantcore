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

unsigned crc32_update(unsigned previous, const void *src, unsigned len)
{
    const unsigned char *p = src;
    unsigned c = ~previous;
    while (len--) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = (c >> 1) ^ (0xedb88320u & -(c & 1));
    }
    return ~c;
}
