#pragma once
void console_putc(char c);

int console_read(void);
void shell(unsigned long hart);
#define VERSION "0.6.6"

void console_init(void);
