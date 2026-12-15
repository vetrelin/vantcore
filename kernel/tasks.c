#include "tasks.h"
#include "console.h"
#include "memory.h"
#include "trap.h"

typedef unsigned long word;
struct task {
    word x[32], kernel_sp, pc;
    word *stack;
    unsigned writes, done;
};
extern word run_slice(struct task *);
extern char __image_start[];
extern word handle_trap(word cause, word pc);

static long write_stdout(struct task *t)
{
    word addr = t->x[11], len = t->x[12];
    if (t->x[10] != 1 || addr < USER_STACK || addr >= USER_TOP ||
        len > USER_TOP-addr) return -1;
    const char *buf = (const char *)t->stack + (addr-USER_STACK);
    for (word i = 0; i < len; ++i) console_putc(buf[i]);
    ++t->writes;
    return len;
}

int tasks_run(int fault_test)
{
    word baseline = used_pages();
    struct task tasks[2];
    unsigned current = 0, finished = 0, faults = 0, switches = 0;
    int ok = 1;
    for (unsigned i = 0; i < 2; ++i) {
        struct task *t = &tasks[i];
        for (unsigned j = 0; j < 32; ++j) t->x[j] = 0;
        t->pc = USER_CODE;
        t->writes = t->done = 0;
        t->stack = page_alloc();
        if (!t->stack) {
            if (i) page_free(tasks[0].stack);
            return 0;
        }
        t->x[2] = USER_TOP;
        t->x[10] = 'A'+i;
        t->x[11] = USER_STACK;
        t->x[12] = fault_test && !i ? (word)__image_start : 0;
    }

    word status;
    __asm__ volatile ("csrrci %0, sstatus, 2" : "=r"(status) :: "memory");
    // Bounded foreground round-robin for the two built-in processes.
    for (unsigned budget = 100; finished < 2 && budget; --budget) {
        struct task *t = &tasks[current];
        user_stack(t->stack);
        word cause = run_slice(t);
        if (cause == ((1UL << 63) | 5)) {
            handle_trap(cause,t->pc);
            ++t->stack[0];
            if (!tasks[1-current].done) ++switches;
        } else if (cause == 8) {
            t->pc += 4;
            if (t->x[17] != 93) {
                t->x[10] = t->x[17] == 64 ? write_stdout(t) : -1;
                continue;
            }
            if (t->x[10] || t->writes != 3 || t->stack[0] < 3) ok = 0;
            t->done = 1;
            ++finished;
        } else {
            if (!fault_test || current || cause != 13) ok = 0;
            ++faults;
            t->done = 1;
            ++finished;
        }
        if (!tasks[1-current].done) current = 1-current;
    }
    user_stack(0);
    __asm__ volatile ("csrw sstatus, %0" :: "r"(status) : "memory");
    for (unsigned i = 0; i < 2; ++i)
        if (!page_free(tasks[i].stack)) ok = 0;
    print("\n");
    return ok && finished == 2 && faults == (unsigned)fault_test &&
           (fault_test || switches >= 2) && used_pages() == baseline;
}
