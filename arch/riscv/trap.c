#include "hardware.h"
#include "trap.h"
#include "board.h"
#include "console.h"

extern void trap_entry(void);
extern char after_breakpoint[];
static volatile unsigned long ticks;
static unsigned long deadline;

static void hex(unsigned long n)
{
    print("0x");
    for (int shift = 60; shift >= 0; shift -= 4)
        console_putc("0123456789abcdef"[(n >> shift) & 15]);
}

static _Noreturn void halt(void)
{
    for (;;)
        __asm__ volatile ("wfi");
}

void traps_init(void)
{
    __asm__ volatile ("csrw stvec, %0" :: "r"(trap_entry) : "memory");
}

static void arm_timer(void)
{
    // SBI TIME, function 0, absolute deadline in timebase units.
    register unsigned long a0 __asm__("a0") = deadline;
    register unsigned long a1 __asm__("a1");
    register unsigned long a6 __asm__("a6") = 0;
    register unsigned long a7 __asm__("a7") = 0x54494d45;
    __asm__ volatile ("ecall" : "+r"(a0), "=r"(a1)
                      : "r"(a6), "r"(a7) : "memory");
    if (a0) {
        print("SBI timer unavailable\n");
        halt();
    }
}

#define PERIOD (timer_frequency() / 100)

// Sample the RTC before enabling Sv39. Subsequent reads only need rdtime.
// Zero means this board supplied no wall clock.
#ifdef GOLDFISH_RTC
static unsigned long epoch_ns, epoch_ticks;
#endif

unsigned long long wall_seconds(void)
{
#ifdef GOLDFISH_RTC
    unsigned long now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
    unsigned long delta = now-epoch_ticks;
    return epoch_ns/1000000000UL + delta/timer_frequency() +
        (epoch_ns%1000000000UL + delta%timer_frequency()*1000000000UL/timer_frequency())/1000000000UL;
#else
    return 0;
#endif
}

void timer_start(void)
{
    unsigned long now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
#ifdef GOLDFISH_RTC
    volatile unsigned *rtc = (volatile unsigned *)GOLDFISH_RTC;
    unsigned low = rtc[0]; // reading LOW latches HIGH
    epoch_ns = ((unsigned long)rtc[1]<<32) | low;
    epoch_ticks = now;
#endif
    deadline = now + PERIOD;
    arm_timer();
    __asm__ volatile ("csrs sie, %0\n csrsi sstatus, 2"
                      :: "r"(1UL << 5) : "memory");
}

unsigned long timer_ticks(void)
{
    return ticks;
}

unsigned long handle_trap(unsigned long cause, unsigned long pc)
{
    if (cause == ((1UL << 63) | 5)) {
        unsigned long now;
        __asm__ volatile ("rdtime %0" : "=r"(now));
        deadline += PERIOD;
        if (deadline <= now)
            deadline = now + PERIOD;
        arm_timer();
        ++ticks;
        return pc;
    }
    if (cause == 3 && pc == (unsigned long)test_breakpoint) {
        print("Breakpoint at ");
        hex(pc);
        print("\n");
        return (unsigned long)after_breakpoint;
    }
    print("Fatal trap scause=");
    hex(cause);
    print(" sepc=");
    hex(pc);
    print("\n");
    halt();
}
