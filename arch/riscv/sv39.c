#include "tasks.h"
#include "memory.h"
#include "board.h"

typedef unsigned long word;
enum { VALID = 1, READ = 2, WRITE = 4, EXEC = 8, ACCESSED = 64, USER = 16, DIRTY = 128 };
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

extern char __user_start[];
static word *stack_slot;

void user_stack(void *page)
{
    *stack_slot = page ? ((word)page >> 2) | VALID | RW | ACCESSED | USER : 0;
    __asm__ volatile ("sfence.vma" ::: "memory");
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
#ifdef VIRTIO_BASE
    for (word i = 0; i < VIRTIO_SLOTS; ++i) {
        word addr = VIRTIO_BASE + i * PAGE_SIZE;
        if (!map(root,addr,addr,0,RW)) return 0;
    }
#endif

    // Only the demo code and current stack are accessible from U-mode.
    if (!map(root,USER_CODE,(word)__user_start,0,READ | EXEC | USER)) return 0;
    stack_slot = map(root,USER_STACK,0,0,RW);
    if (!stack_slot) return 0;
    user_stack(0);

    // Check actual translation via a temporary alias outside the RAM range.
    volatile word *page = page_alloc();
    if (!page) return 0;
    word alias = UART_BASE + 16 * PAGE_SIZE;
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
