#pragma once
void console_putc(char c);

int console_read(void);
void shell(const unsigned char *dtb, unsigned long hart);
#define VERSION "0.3-dev"

void console_init(void);
