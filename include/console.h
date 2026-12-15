#pragma once
void console_putc(char c);

int console_read(void);
void shell(unsigned long hart);
#define VERSION "0.5"

void console_init(void);
