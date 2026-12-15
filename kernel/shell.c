#include "console.h"
#include "trap.h"
#include "fetch.h"

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

void shell(const unsigned char *dtb, unsigned long hart)
{
    char line[64];
    unsigned n = 0;
    int cr = 0;
    print("Type help for commands.\nvantcore> ");
    for (;;) {
        int c = console_read();
        if (c < 0) {
            __asm__ volatile ("wfi");
            continue;
        }
        int skip = cr && c == '\n';
        cr = c == '\r';
        if (skip) continue;
        if (cr || c == '\n') {
            print("\n");
            while (n && line[n-1] == ' ') --n;
            line[n] = 0;
            if (equal(line, "fetch")) fetch(dtb, hart, 0);
            else if (equal(line, "fetch full")) fetch(dtb, hart, 1);
            else if (equal(line, "help")) print("fetch  System information\nfetch full  Full logo (UTF-8)\nclear  Clear screen\nhelp   List commands\n");
            else if (equal(line, "clear")) print("\033[2J\033[H");
            else if (n) print("Unknown command. Type help.\n");
            n = 0;
            print("vantcore> ");
        } else if (c == 8 || c == 127) {
            if (n) { --n; print("\b \b"); }
        } else if (c >= 32 && c <= 126 && (n || c != ' ') && n < sizeof line - 1) {
            line[n++] = c;
            console_putc(c);
        }
    }
}
