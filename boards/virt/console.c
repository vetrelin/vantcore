#include "console.h"

// QEMU virt NS16550. Bit 5 indicates space in the transmit register.
void console_putc(char c)
{
    volatile unsigned char *uart = (volatile unsigned char *)0x10000000UL;
    while (!(uart[5] & 0x20)) {}
    uart[0] = c;
}
