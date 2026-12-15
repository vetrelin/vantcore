#include "memory.h"
#include "board.h"

typedef unsigned long word;
enum { VALID = 1, READ = 2, WRITE = 4, EXEC = 8, ACCESSED = 64, DIRTY = 128 };
#define LARGE (512UL * PAGE_SIZE)
#define RW (READ | WRITE | DIRTY)
extern char __image_start[], __writable_start[];

// All permanent mappings are identity mappings, accessible only in S-mode.
static word *map(word *table, word va, word pa, unsigned level, word flags)
{
    for (int i = 2; i >= (int)level; --i) {
        word *slot = &table[(va >> (12 + 9*i)) & 511];
        if (i == (int)level) {
            if (*slot) return 0;
            *slot = (pa >> 2) | flags | VALID | ACCESSED;
            return slot;
        }
        if (*slot & (READ | WRITE | EXEC)) return 0;
        if (!*slot) {
            word *child = page_alloc();
            if (!child) return 0;
            *slot = ((word)child >> 2) | VALID;
        }
        table = (word *)((*slot >> 10) << 12);
    }
    return 0;
}

int sv39_init(void)
{
    word *root = page_alloc();
    word end = pool_end();
    if (!root || end > (1UL << 38)) return 0;
    for (word p = (word)__image_start; p < end; ) {
        int writable = p >= (word)__writable_start;
        int large = writable && !(p % LARGE) && end-p >= LARGE;
        if (!map(root,p,p,large,writable ? RW : READ | EXEC)) return 0;
        p += large ? LARGE : PAGE_SIZE;
    }
    if (!map(root,UART_BASE,UART_BASE,0,RW)) return 0;

    // Check actual translation via a temporary alias outside the RAM range.
    volatile word *page = page_alloc();
    if (!page) return 0;
    word alias = UART_BASE + PAGE_SIZE;
    word *slot = map(root,alias,(word)page,0,RW);
    if (!slot) return 0;

    word satp = (8UL << 60) | ((word)root >> 12), active;
    __asm__ volatile ("sfence.vma\n csrw satp, %1\n sfence.vma\n csrr %0, satp"
                      : "=r"(active) : "r"(satp) : "memory");
    if (active != satp) return 0;
    *(volatile word *)alias = 0x56434f52UL;
    int ok = *page == 0x56434f52UL;
    *slot = 0;
    __asm__ volatile ("sfence.vma" ::: "memory");
    return page_free((void *)page) && ok;
}
