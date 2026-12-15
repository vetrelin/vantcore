#include "console.h"

static volatile unsigned long boot_count;

static void print(const char *s)
{
    while (*s) {
        if (*s == '\n')
            console_putc('\r');
        console_putc(*s++);
    }
}

void kmain(unsigned long hart, const unsigned char *dtb)
{
    print("Vantcore 0.1 | RV64\n");
    if (boot_count++ || hart != 0) {
        print("Unexpected boot state\n");
        return;
    }
    if (!dtb || dtb[0] != 0xd0 || dtb[1] != 0x0d ||
        dtb[2] != 0xfe || dtb[3] != 0xed) {
        print("Missing device tree signature\n");
        return;
    }
    print("hart 0 | BSS OK | DTB magic OK\n");
    print("Vantcore: idle\n");
}
