#include "vfs.h"
#include "tasks.h"
#include "console.h"
#include "memory.h"
#include "trap.h"

typedef unsigned long word;
struct task {
    word x[32], kernel_sp, pc;
    word *stack;
    unsigned writes, done;
    struct files files;
};
extern word run_slice(struct task *);
extern char __image_start[];
extern word handle_trap(word cause, word pc);

static long dispatch(struct task *t)
{
    word nr = t->x[17], fd = t->x[10], addr = t->x[11], len = t->x[12];
    if (nr == SYS_OPEN) {
        if (fd < USER_STACK || fd >= USER_TOP || addr > OPEN_MASK) return BAD_PATH;
        const char *path = (char *)t->stack + (fd-USER_STACK);
        for (word i = 0; i < USER_TOP-fd && i < PATH_MAX_V; ++i)
            if (!path[i]) return vfs_open(&t->files,path,addr);
        return BAD_PATH;
    }
    if (fd >= 11) return BAD_FD;
    if (nr == SYS_COMMIT) return vfs_commit(&t->files,fd);
    if (nr == SYS_CLOSE) return vfs_close(&t->files,fd);
    if (addr < USER_STACK || addr >= USER_TOP || len > USER_TOP-addr) return BAD_PATH;
    char *buf = (char *)t->stack + (addr-USER_STACK);
    if (nr == SYS_READ) return vfs_read(&t->files,fd,buf,len);
    if (nr != SYS_WRITE) return BAD_FD;
    if (fd != 1) return vfs_write(&t->files,fd,buf,len);
    for (word i = 0; i < len; ++i) console_putc(buf[i]);
    ++t->writes;
    return len;
}

static void init_task(struct task *t)
{
    for (unsigned j = 0; j < 32; ++j) t->x[j] = 0;
    t->pc = USER_CODE;
    t->writes = t->done = 0;
    t->x[2] = USER_TOP;
    t->stack = page_alloc();
    if (t->stack) vfs_init_files(&t->files);
}

int tasks_run(int fault_test)
{
    word baseline = used_pages();
    struct task tasks[2];
    unsigned current = 0, finished = 0, faults = 0, switches = 0;
    int ok = 1;
    for (unsigned i = 0; i < 2; ++i) {
        struct task *t = &tasks[i];
        init_task(t);
        if (!t->stack) {
            if (i) {
                vfs_close_all(&tasks[0].files);
                page_free(tasks[0].stack);
            }
            return 0;
        }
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
            if (t->x[17] != SYS_EXIT) {
                t->x[10] = dispatch(t);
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
    for (unsigned i = 0; i < 2; ++i) {
        vfs_close_all(&tasks[i].files);
        if (!page_free(tasks[i].stack)) ok = 0;
    }
    print("\n");
    return ok && finished == 2 && faults == (unsigned)fault_test &&
           (fault_test || switches >= 2) && used_pages() == baseline;
}

extern char __user_start[], copy_program[];

// The shell waits for cp. Timer traps still return to the supervisor.
int copy_task(const char *src, const char *dst)
{
    struct task t;
    init_task(&t);
    if (!t.stack) return FULL;
    t.pc += (word)copy_program - (word)__user_start;
    char *args = (char *)t.stack;
    for (unsigned i = 0; i < PATH_MAX_V; ++i) {
        args[i] = *src ? *src++ : 0;
        args[i+PATH_MAX_V] = *dst ? *dst++ : 0;
    }
    t.x[10] = USER_STACK;
    t.x[11] = USER_STACK + PATH_MAX_V;
    word status;
    int result = IO_ERROR;
    __asm__ volatile ("csrrci %0, sstatus, 2" : "=r"(status) :: "memory");
    user_stack(t.stack);
    for (;;) {
        word cause = run_slice(&t);
        if (cause == ((1UL << 63) | 5)) handle_trap(cause,t.pc);
        else if (cause != 8) break;
        else if (t.x[17] == SYS_EXIT) {
            result = (int)t.x[10];
            break;
        } else {
            t.pc += 4;
            t.x[10] = dispatch(&t);
        }
    }
    user_stack(0);
    __asm__ volatile ("csrw sstatus, %0" :: "r"(status) : "memory");
    vfs_close_all(&t.files);
    page_free(t.stack);
    return result;
}
