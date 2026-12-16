#include "syscall.h"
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
        if (syscall(SYS_WRITE, 1, (word)message, 2) != 2)
            syscall(SYS_EXIT, 1, 0, 0);
        // No yield. Only timer preemption advances the per-task counter.
        while (*quanta <= i) {}
    }
    syscall(SYS_EXIT, 0, 0, 0);
    for (;;) {}
}

// Both paths are supplied on this task's own stack.
__attribute__((section(".user.copy"), noreturn))
void copy_program(word src, word dst)
{
    char buf[1024];
    long in = syscall(SYS_OPEN,src,0,0), rc = in;
    if (in >= 0) {
        long out = syscall(SYS_OPEN,dst,OPEN_WRITE | OPEN_CREATE | OPEN_EXCL | OPEN_STAGED,0);
        rc = out;
        if (out >= 0) {
            for (;;) {
                rc = syscall(SYS_READ,in,(word)buf,sizeof buf);
                if (rc <= 0) break;
                long written = syscall(SYS_WRITE,out,(word)buf,rc);
                if (written != rc) {
                    rc = written < 0 ? written : IO_ERROR;
                    break;
                }
            }
            if (!rc) rc = syscall(SYS_COMMIT,out,0,0);
            else syscall(SYS_CLOSE,out,0,0);
        }
        syscall(SYS_CLOSE,in,0,0);
    }
    syscall(SYS_EXIT,rc,0,0);
    for (;;) {}
}
