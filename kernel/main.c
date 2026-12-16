#include "vfs.h"
#include "tasks.h"
#include "memory.h"
#include "board.h"
#include "console.h"
#include "trap.h"

static volatile unsigned long boot_count;

void print(const char *s)
{
    while (*s) {
        if (*s == '\n')
            console_putc('\r');
        console_putc(*s++);
    }
}

void kmain(unsigned long hart, const unsigned char *dtb)
{
    traps_init();
    console_init();
    print("Vantcore " VERSION " | RV64 | " BOARD_NAME "\n");
    if (boot_count++ || hart != 0) {
        print("Unexpected boot state\n");
        return;
    }
    if (!dtb || dtb[0] != 0xd0 || dtb[1] != 0x0d ||
        dtb[2] != 0xfe || dtb[3] != 0xed) {
        print("Missing device tree signature\n");
        return;
    }
    print("hart 0 | BSS OK | DTB magic OK\n");
    test_breakpoint();
    print("Breakpoint resumed\n");
    if (!memory_init(dtb)) {
        print("Memory initialization failed\n");
        return;
    }
    timer_start();
    while (timer_ticks() < 100)
        __asm__ volatile ("wfi");
    print("Timer: 100 ticks\n");
    print("Physical pages: OK\n");
    if (!sv39_init()) {
        print("Sv39 initialization failed\n");
        return;
    }
    unsigned long before = timer_ticks();
    while (timer_ticks() == before) __asm__ volatile ("wfi");
    print("Sv39: translation OK\n");
    print("Round robin: ");
    if (!tasks_run(0)) { print("Scheduler failed\n"); return; }
    print("Isolation: ");
    if (!tasks_run(1)) { print("Isolation failed\n"); return; }
    print("U-mode: OK\n");
    const struct block *disk = board_disk();
    if (!disk) print("Disk: unavailable\n");
    else if (!vfs_mount(vantfs_mount(disk))) print("Disk: invalid VantFS\n");
    else {
        struct fs_info info;
        vfs_info(&info);
        print("VantFS mounted at /\n");
        if (info.degraded) print("VantFS: recovery mode (read-only)\n");
    }
    shell(hart);
}
