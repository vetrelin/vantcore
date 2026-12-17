#pragma once
void console_putc(char c);

int console_read(void);
void shell(unsigned long hart);
#define VERSION "0.6.9.5"

#define ANSI_CYAN  "\033[1;36m"
#define ANSI_GREEN "\033[1;32m"
#define ANSI_RED   "\033[1;31m"
#define ANSI_RESET "\033[0m"

void console_style(const char *style);
void console_error(const char *message);

void console_init(void);
