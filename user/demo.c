// Position-independent, single-page U-mode program. No kernel references.
typedef unsigned long word;

static inline __attribute__((always_inline))
long syscall(word id, word x, word y, word z)
{
    register word a0 __asm__("a0") = x;
    register word a1 __asm__("a1") = y;
    register word a2 __asm__("a2") = z;
    register word a7 __asm__("a7") = id;
    __asm__ volatile ("ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a7) : "memory");
    return a0;
}

__attribute__((section(".user"), noreturn))
void demo(unsigned char name, volatile word *quanta, word fault)
{
    char message[2] = {name, ' '};
    if (fault) (void)*(volatile word *)fault;
    for (word i = 0; i < 3; ++i) {
        if (syscall(64, 1, (word)message, 2) != 2)
            syscall(93, 1, 0, 0);
        // No yield. Only timer preemption advances the per-task counter.
        while (*quanta <= i) {}
    }
    syscall(93, 0, 0, 0);
    for (;;) {}
}
