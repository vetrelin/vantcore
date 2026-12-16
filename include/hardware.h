#pragma once
struct hardware {
    char model[96], isa[64];
    unsigned harts, timebase;
    unsigned long pool_end;
};
extern const struct hardware *const hardware;
unsigned long hardware_scan(const unsigned char *dt, unsigned long start);
unsigned long timer_frequency(void);
