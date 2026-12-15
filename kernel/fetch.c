#include "board.h"
#include "console.h"
#include "fetch.h"
#include "trap.h"

#include "memory.h"
extern char __image_start[], __stack_top[];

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

// Paint contiguous runs with the ANSI background; never draw punctuation.
static void logo_row(unsigned row)
{
    int on = 0;
    for (unsigned col = 0; col < 44; ++col) {
        unsigned x = (col * 66 + 21) / 43;
        unsigned y = 3*row;
        int filled = pixel(x,y) + pixel(x,y+1) + pixel(x,y+2) >= 2;
        if (filled != on) print(filled ? "\033[46m" : "\033[0m");
        console_putc(' ');
        on = filled;
    }
    print("\033[0m  ");
}

void fetch(unsigned long hart)
{
    unsigned long ram = ram_size(), now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
    print("\n");
    for (unsigned i = 0; i < 13; ++i) {
        logo_row(i);
        switch (i) {
        case 1: print("\033[1;36mVantcore " VERSION "\033[0m"); break;
        case 2: break;
        case 3: print("Target    " BOARD_NAME); break;
        case 4: print("Arch      RV"); number(__riscv_xlen); break;
        case 5: print("Hart ID   "); number(hart); break;
        case 6: print("RAM       ");
            if (ram) { number(ram >> 20); print(" MiB (DTB)"); }
            else print("unknown");
            break;
        case 7: print("Kernel    "); number((unsigned long)__stack_top -
                     (unsigned long)__image_start); print(" B reserved"); break;
        case 8: print("Free      "); number(free_pages()); print(" pages"); break;
        case 9: print("In use    "); number(used_pages()); print(" pages"); break;
        case 10: print("Timebase  "); number(TIMEBASE_HZ); print(" Hz"); break;
        case 11: print("Ticks     "); number(timer_ticks()); break;
        case 12: print("Clock     "); number(now / TIMEBASE_HZ); print(" s"); break;
        }
        print("\n");
    }
    print("\n");
}
