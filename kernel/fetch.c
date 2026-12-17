#include "hardware.h"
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

static void logo_row(unsigned row)
{
    unsigned y = row * 3;
    console_style(ANSI_CYAN);
    for (unsigned col = 0; col < 44; ++col) {
        unsigned x = (col * 66 + 21) / 43;
        console_putc(pixel(x,y+1) ? '#' : pixel(x,y) ? '\'' :
                     pixel(x,y+2) ? '_' : ' ');
    }
    console_style(ANSI_RESET);
    print("  ");
}

void fetch(unsigned long hart)
{
    unsigned long ram = ram_size(), now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
    print("\n");
    for (unsigned i = 0; i < 13; ++i) {
        logo_row(i);
        switch (i) {
        case 1:
            console_style(ANSI_CYAN);
            print("Vantcore " VERSION);
            console_style(ANSI_RESET);
            break;
        case 2: print("---------------------"); break;
        case 3: print("Model     "); print(*hardware->model ? hardware->model : "unknown"); break;
        case 4: print("ISA       "); print(*hardware->isa ? hardware->isa : "unknown"); break;
        case 5: print("Hart ID   "); number(hart);
            print("  Harts ");
            if (hardware->harts) number(hardware->harts); else print("unknown");
            break;
        case 6: print("RAM       ");
            if (ram) { number(ram >> 20); print(" MiB (DTB)"); }
            else print("unknown");
            break;
        case 7: print("Kernel    "); number((unsigned long)__stack_top -
                     (unsigned long)__image_start); print(" B reserved"); break;
        case 8: print("Free      "); number(free_pages()); print(" pages"); break;
        case 9: print("In use    "); number(used_pages()); print(" pages"); break;
        case 10: print("Timebase  "); if (hardware->timebase) { number(hardware->timebase); print(" Hz"); }
            else print("unknown");
            break;
        case 11: print("Ticks     "); number(timer_ticks()); break;
        case 12: print("Clock     "); number(now / timer_frequency()); print(" s"); break;
        }
        print("\n");
    }
    print("Stack watermark "); number(stack_watermark()); print(" B");
    print("  Peak allocation "); number(peak_pages()); print(" pages\n\n");
}
