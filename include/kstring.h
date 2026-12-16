#pragma once
#include <stddef.h>

// Required by compiler-generated copies in a freestanding kernel.
void *memcpy(void *restrict dst, const void *restrict src, size_t len);
void *memset(void *dst, int value, size_t len);
