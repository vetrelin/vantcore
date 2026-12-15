#include "board.h"
#include "console.h"
#include "fetch.h"
#include "trap.h"

typedef const unsigned char *Bytes;
extern char __image_start[], __stack_top[];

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

// Read only root memory nodes. Unsupported layouts yield "unknown".
static unsigned long memory_bytes(Bytes dt)
{
    unsigned long size = be32(dt+4), off = be32(dt+8), names = be32(dt+12);
    unsigned long ns = be32(dt+32), len = be32(dt+36);
    if (size < 40 || size > (16UL << 20) || off > size || names > size ||
        len > size-off || ns > size-names) return 0;
    Bytes p = dt+off, end = p+len, strings = dt+names, reg = 0;
    unsigned long ac = 2, sc = 1, total = 0, bytes = 0;
    unsigned depth = 0;
    int memory = 0, disabled = 0;
    while (end-p >= 4) {
        unsigned long token = be32(p);
        p += 4;
        if (token == 1) {
            ++depth;
            if (depth == 2) {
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
            if (depth == 2 && memory && !disabled) {
                if (!reg || ac < 1 || ac > 2 || sc < 1 || sc > 2) return 0;
                unsigned stride = 4*(ac+sc);
                if (bytes % stride) return 0;
                for (unsigned long i = 0; i < bytes; i += stride) {
                    Bytes s = reg+i+4*ac;
                    unsigned long n = be32(s);
                    if (sc == 2) n = (n << 32) | be32(s+4);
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
            } else if (depth == 2) {
                if (match(name,limit,"device_type")) memory = match(p,p+n,"memory");
                if (match(name,limit,"status"))
                    disabled = !match(p,p+n,"okay") && !match(p,p+n,"ok");
                if (match(name,limit,"reg")) { reg = p; bytes = n; }
            }
            p += padded;
        } else if (token == 9) return depth ? 0 : total;
        else if (token != 4) return 0;
    }
    return 0;
}

static void number(unsigned long n)
{
    char buf[21];
    unsigned i = sizeof buf;
    do { buf[--i] = '0' + n % 10; } while ((n /= 10));
    while (i < sizeof buf) console_putc(buf[i++]);
}

#include "logo.h"

static int pixel(unsigned x, unsigned y)
{
    return (mark[y][x / 8] >> (7 - x % 8)) & 1;
}

// QEMU's graphical serial console has an 8x16 bitmap font.
static void compact_row(unsigned row)
{
    unsigned y = row * 3;
    print("\033[1;36m");
    for (unsigned col = 0; col < 44; ++col) {
        unsigned x = (col * 66 + 21) / 43;
        console_putc(pixel(x,y+1) ? '#' : pixel(x,y) ? '\'' :
                     pixel(x,y+2) ? '_' : ' ');
    }
    print("\033[0m  ");
}

static void full_logo(void)
{
    static const char *const blocks[] = {" ", "\xe2\x96\x80", "\xe2\x96\x84", "\xe2\x96\x88"};
    print("\033[1;36m");
    for (unsigned y = 0; y < 39; y += 2) {
        for (unsigned x = 0; x < 67; ++x)
            print(blocks[pixel(x,y) | (pixel(x,y+1) << 1)]);
        print("\n");
    }
    print("\033[0m");
}

void fetch(Bytes dtb, unsigned long hart, int full)
{
    unsigned long ram = memory_bytes(dtb), now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
    print("\n");
    for (unsigned i = 0; i < 13; ++i) {
        if (!full) compact_row(i);
        else if (i < 1 || i > 10) continue;
        switch (i) {
        case 1: print("\033[1;36mVantcore " VERSION "\033[0m"); break;
        case 2: print("---------------------"); break;
        case 3: print("Target    " BOARD_NAME); break;
        case 4: print("Arch      RV"); number(__riscv_xlen); break;
        case 5: print("Hart ID   "); number(hart); break;
        case 6: print("RAM       ");
            if (ram) { number(ram >> 20); print(" MiB (DTB)"); }
            else print("unknown");
            break;
        case 7: print("Kernel    "); number((unsigned long)__stack_top -
                     (unsigned long)__image_start); print(" B reserved"); break;
        case 8: print("Timebase  "); number(TIMEBASE_HZ); print(" Hz"); break;
        case 9: print("Ticks     "); number(timer_ticks()); break;
        case 10: print("Clock     "); number(now / TIMEBASE_HZ); print(" s"); break;
        }
        print("\n");
    }
    if (full) full_logo();
    print("\n");
}
