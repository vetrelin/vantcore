#include "console.h"

// D1 UART0, initialized by U-Boot. Registers are four bytes apart.
void console_putc(char c)
{
    volatile unsigned int *uart = (volatile unsigned int *)0x02500000UL;
    while (!(uart[5] & 0x20)) {}
    uart[0] = (unsigned char)c;
}
