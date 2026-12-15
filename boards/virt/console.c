#include "console.h"

// QEMU virt NS16550. Bit 5 indicates space in the transmit register.
void console_putc(char c)
{
    volatile unsigned char *uart = (volatile unsigned char *)0x10000000UL;
    while (!(uart[5] & 0x20)) {}
    uart[0] = c;
}

int console_read(void)
{
    volatile unsigned char *uart = (volatile unsigned char *)0x10000000UL;
    return (uart[5] & 1) ? (int)(uart[0] & 255) : -1;
}

void console_init(void)
{
    volatile unsigned char *uart = (volatile unsigned char *)0x10000000UL;
    uart[2] = 1; // Enable the receive FIFO for pasted commands.
}
