#include "memory.h"
#include "hardware.h"

extern char __stack_top[];
static unsigned long first, limit, ram, count, used, hint, peak;
static unsigned char *bits;

unsigned long ram_size(void) { return ram; }
unsigned long free_pages(void) { return count-used; }
unsigned long used_pages(void) { return used; }

unsigned long peak_pages(void) { return peak; }

// Highest observed overwrite of the boot pattern, rounded to a word.
// Untouched stack slots and coincidentally matching words can hide usage.
unsigned long stack_watermark(void)
{
    extern char __stack_bottom[];
    unsigned long p = (unsigned long)__stack_bottom;
    while (p < (unsigned long)__stack_top &&
           *(volatile unsigned long *)p == 0x5a5a5a5a5a5a5a5aUL)
        p += sizeof(unsigned long);
    return (unsigned long)__stack_top - p;
}

void *page_alloc(void)
{
    if (used == count) return 0;
    while (bits[hint/8] & (1u << (hint%8)))
        hint = (hint+1) % count;
    bits[hint/8] |= 1u << (hint%8);
    ++used;
    if (used > peak) peak = used;
    unsigned long *p = (unsigned long *)(first + hint*PAGE_SIZE);
    for (unsigned i = 0; i < PAGE_SIZE/sizeof *p; ++i) p[i] = 0;
    return p;
}

int page_free(void *page)
{
    unsigned long addr = (unsigned long)page;
    if (addr < first || addr >= limit || addr % PAGE_SIZE) return 0;
    unsigned long i = (addr-first)/PAGE_SIZE;
    unsigned mask = 1u << (i%8);
    if (!(bits[i/8] & mask)) return 0;
    bits[i/8] &= ~mask;
    hint = i;
    --used;
    return 1;
}

int memory_init(const unsigned char *dt)
{
    first = ((unsigned long)__stack_top + PAGE_SIZE-1) & ~(PAGE_SIZE-1);
    ram = hardware_scan(dt,first);
    limit = hardware->pool_end;
    limit &= ~(PAGE_SIZE-1);
    if (!ram || limit <= first) return 0;
    bits = (unsigned char *)first;
    unsigned long bytes = ((limit-first)/PAGE_SIZE + 7)/8;
    first += (bytes+PAGE_SIZE-1) & ~(PAGE_SIZE-1);
    if (first >= limit || limit-first < 2*PAGE_SIZE) return 0;
    count = (limit-first)/PAGE_SIZE;
    for (unsigned long i = 0; i < bytes; ++i) bits[i] = 0;

    // Check isolation, invalid frees, reuse and clearing before enabling the shell.
    volatile unsigned char *a = page_alloc();
    void *b = page_alloc();
    if (!a || !b || a == b || used != 2) return 0;
    *a = 42;
    if (page_free((void *)(a+1)) || page_free(bits) || !page_free((void *)a)
        || page_free((void *)a) || page_alloc() != a || *a) return 0;
    return page_free(b) && page_free((void *)a) && used == 0;
}

unsigned long pool_end(void) { return limit; }
