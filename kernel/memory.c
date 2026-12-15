#include "memory.h"

typedef const unsigned char *Bytes;
extern char __image_start[], __stack_top[];

// Keep one contiguous pool after the kernel. Trim at the first reservation.
static unsigned long first, limit, ram, count, used, hint;
static unsigned char *bits;

static int exclude(unsigned long addr, unsigned long size)
{
    if (addr + size < addr) return 0;
    if (size && addr + size > first && addr < limit)
        limit = addr;
    return 1;
}

static unsigned long be32(Bytes p)
{
    return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 |
           (unsigned long)p[2] << 8 | p[3];
}

static int match(Bytes p, Bytes end, const char *s)
{
    while (p < end && *s && *p == *s) { ++p; ++s; }
    return !*s && p < end && !*p;
}


static unsigned long scan_tree(Bytes dt)
{
    unsigned long size = be32(dt+4), off = be32(dt+8), names = be32(dt+12);
    unsigned long ns = be32(dt+32), len = be32(dt+36);
    if (size < 40 || size > (16UL << 20) || off > size || names > size ||
        len > size-off || ns > size-names) return 0;
    if (!exclude((unsigned long)dt, size)) return 0;
    unsigned long rs = be32(dt+16);
    for (;;) {
        if (rs > size-16) return 0;
        unsigned long addr = (be32(dt+rs)<<32) | be32(dt+rs+4);
        unsigned long n = (be32(dt+rs+8)<<32) | be32(dt+rs+12);
        if (!addr && !n) break;
        if (!exclude(addr,n)) return 0;
        rs += 16;
    }
    Bytes p = dt+off, end = p+len, strings = dt+names, reg = 0;
    unsigned long ac = 2, sc = 1, total = 0, bytes = 0;
    unsigned depth = 0;
    int memory = 0, disabled = 0, reserved = 0;
    unsigned long bank_end = 0;
    while (end-p >= 4) {
        unsigned long token = be32(p);
        p += 4;
        if (token == 1) {
            ++depth;
            if (depth == 2) reserved = match(p,end,"reserved-memory");
            if (depth == 2 || (reserved && depth == 3)) {
                memory = disabled = 0;
                reg = 0;
            }
            Bytes start = p;
            while (p < end && *p) ++p;
            if (p == end) return 0;
            unsigned pad = 4 - ((p-start) & 3);
            if (end-p < pad) return 0;
            p += pad;
        } else if (token == 2) {
            if (!depth) return 0;
            if (((depth == 2 && memory) || (reserved && depth == 3)) && !disabled) {
                if (!reg || ac < 1 || ac > 2 || sc < 1 || sc > 2) return 0;
                unsigned stride = 4*(ac+sc);
                if (bytes % stride) return 0;
                for (unsigned long i = 0; i < bytes; i += stride) {
                    Bytes s = reg+i+4*ac;
                    unsigned long n = be32(s);
                    if (sc == 2) n = (n << 32) | be32(s+4);
                    unsigned long addr = be32(reg+i);
                    if (ac == 2) addr = (addr<<32) | be32(reg+i+4);
                    if (addr+n < addr) return 0;
                    if (reserved) {
                        if (!exclude(addr,n)) return 0;
                        continue;
                    }
                    if (addr <= (unsigned long)__image_start && addr+n > first)
                        bank_end = addr+n;
                    if (total+n < total) return 0;
                    total += n;
                }
            }
            --depth;
        } else if (token == 3) {
            if (end-p < 8) return 0;
            unsigned long n = be32(p), key = be32(p+4);
            p += 8;
            unsigned long padded = (n+3) & ~3UL;
            if (key >= ns || padded > (unsigned long)(end-p)) return 0;
            Bytes name = strings+key, limit = strings+ns;
            if (depth == 1 && n == 4) {
                if (match(name,limit,"#address-cells")) ac = be32(p);
                if (match(name,limit,"#size-cells")) sc = be32(p);
            } else if (reserved && depth == 2) {
                if (match(name,limit,"ranges") && n) return 0;
                if (match(name,limit,"#address-cells") && (n != 4 || be32(p) != ac)) return 0;
                if (match(name,limit,"#size-cells") && (n != 4 || be32(p) != sc)) return 0;
            } else if (depth == 2 || (reserved && depth == 3)) {
                if (match(name,limit,"device_type")) memory = match(p,p+n,"memory");
                if (match(name,limit,"status"))
                    disabled = !match(p,p+n,"okay") && !match(p,p+n,"ok");
                if (match(name,limit,"reg")) { reg = p; bytes = n; }
            }
            p += padded;
        } else if (token == 9) {
            if (bank_end < limit) limit = bank_end;
            return depth ? 0 : total;
        }
        else if (token != 4) return 0;
    }
    return 0;
}

unsigned long ram_size(void) { return ram; }
unsigned long free_pages(void) { return count-used; }
unsigned long used_pages(void) { return used; }

void *page_alloc(void)
{
    if (used == count) return 0;
    while (bits[hint/8] & (1u << (hint%8)))
        hint = (hint+1) % count;
    bits[hint/8] |= 1u << (hint%8);
    ++used;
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

int memory_init(Bytes dt)
{
    first = ((unsigned long)__stack_top + PAGE_SIZE-1) & ~(PAGE_SIZE-1);
    limit = ~0UL;
    ram = scan_tree(dt);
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
