#pragma once
void traps_init(void);
void test_breakpoint(void);
void timer_start(void);
unsigned long timer_ticks(void);
void print(const char *s);
unsigned long long wall_seconds(void);
