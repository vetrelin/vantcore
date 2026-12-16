#include "hardware.h"
#include "board.h"

static struct hardware info;
const struct hardware *const hardware = &info;
static unsigned long first, limit;

unsigned long timer_frequency(void)
{
    return info.timebase ? info.timebase : TIMEBASE_HZ;
}

// Save strings before Sv39 removes access to the firmware tree.
static void label(char *dst, unsigned capacity, const unsigned char *p,
                  unsigned long n, int base)
{
    unsigned i = 0;
    while (i < n && p[i] && !(base && p[i] == '_')) {
        if (p[i] < 32 || p[i] > 126 || i+1 >= capacity) { dst[0] = 0; return; }
        dst[i] = p[i];
        ++i;
    }
    dst[i == n ? 0 : i] = 0;
}

typedef const unsigned char *Bytes;
extern char __image_start[], __stack_top[];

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


unsigned long hardware_scan(Bytes dt, unsigned long start)
{
    info = (struct hardware){0};
    first = start;
    limit = ~0UL;
    int cpus = 0, cpu = 0, offline = 0, boot = 0;
    char isa[64] = {0};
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
            if (depth == 2) cpus = match(p,end,"cpus");
            if (cpus && depth == 3) {
                cpu = offline = boot = 0;
                isa[0] = 0;
            }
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
            if (cpus && depth == 3 && cpu && !offline) {
                ++info.harts;
                if (boot) for (unsigned j = 0; j < sizeof isa; ++j) info.isa[j] = isa[j];
            }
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
            if (depth == 1 && match(name,limit,"model"))
                label(info.model,sizeof info.model,p,n,0);
            if (cpus && depth == 2 && match(name,limit,"timebase-frequency") &&
                n == 4 && be32(p) >= 100) info.timebase = be32(p);
            if (cpus && depth == 3) {
                if (match(name,limit,"device_type")) cpu = match(p,p+n,"cpu");
                if (match(name,limit,"status"))
                    offline = !match(p,p+n,"okay") && !match(p,p+n,"ok");
                if (match(name,limit,"reg"))
                    boot = (n == 4 || n == 8) && !be32(p) && (n == 4 || !be32(p+4));
                if (match(name,limit,"riscv,isa") ||
                    (!isa[0] && match(name,limit,"riscv,isa-base")))
                    label(isa,sizeof isa,p,n,1);
            }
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
            info.pool_end = limit;
            return depth ? 0 : total;
        }
        else if (token != 4) return 0;
    }
    return 0;
}
