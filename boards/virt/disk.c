#include "hardware.h"
#include "block.h"
#include "board.h"
#include "memory.h"
#include "trap.h"

// Modern virtio-mmio, split queue. One request at a time, polled completion.
typedef unsigned long u64;
typedef unsigned short u16;
enum { N = 8, NEXT = 1, DEVICE_WRITES = 2, FLUSH = 4 };
struct desc { u64 addr; unsigned len; u16 flags, next; };
struct queue {
    struct desc desc[N];
    struct { u16 flags, idx, ring[N], event; } avail;
    struct { u16 flags, idx; struct { unsigned id, len; } ring[N]; u16 event; } used;
    struct { unsigned type, reserved; u64 sector; } header;
    unsigned char status, data[SECTOR];
};
_Static_assert(sizeof(struct queue) <= PAGE_SIZE, "virtqueue size");
static volatile struct queue *q;
static volatile unsigned *regs;
#define REG(off) regs[(off)/4]
static void fence(void) { __asm__ volatile ("fence iorw, iorw" ::: "memory"); }
static u64 clock_now(void)
{
    u64 t;
    __asm__ volatile ("rdtime %0" : "=r"(t));
    return t;
}

static int request(unsigned type, u64 sector)
{
    if (!q) return 0;
    q->header.type = type;
    q->header.sector = sector;
    q->status = 255;
    q->desc[0].next = type == FLUSH ? 2 : 1;
    q->desc[1].flags = NEXT | (type == 0 ? DEVICE_WRITES : 0);
    u16 pos = q->avail.idx;
    q->avail.ring[pos % N] = 0;
    fence();
    q->avail.idx = (u16)(pos + 1);
    fence();
    REG(0x50) = 0;
    fence();
    u64 start = clock_now();
    // A flush can wait for host writes beyond the current sector.
    u64 timeout = (type == FLUSH ? 10 : 2) * timer_frequency();
    while (q->used.idx == pos) {
        if (clock_now() - start > timeout) {
            print(type == FLUSH ? "VirtIO: flush timed out\n" : "VirtIO: request timed out\n");
            REG(0x70) = 0;
            q = 0; // keep the DMA page reserved
            return 0;
        }
    }
    fence();
    REG(0x64) = REG(0x60);
    return q->used.ring[pos % N].id == 0 && q->status == 0;
}

static int read_sector(u64 sector, void *dst)
{
    if (!request(0, sector)) return 0;
    for (unsigned i = 0; i < SECTOR; ++i) ((unsigned char *)dst)[i] = q->data[i];
    return 1;
}

static int write_sector(u64 sector, const void *src)
{
    if (!q) return 0;
    for (unsigned i = 0; i < SECTOR; ++i) q->data[i] = ((const unsigned char *)src)[i];
    return request(1, sector);
}

static int flush(void) { return request(FLUSH, 0); }
static void address(unsigned reg, u64 addr)
{
    REG(reg) = (unsigned)addr;
    REG(reg+4) = addr >> 32;
}

const struct block *board_disk(void)
{
    static struct block disk = {0, read_sector, write_sector, flush};
    for (unsigned i = 0; i < VIRTIO_SLOTS; ++i) {
        regs = (volatile unsigned *)(VIRTIO_BASE + i * PAGE_SIZE);
        if (REG(0) != 0x74726976 || REG(4) != 2 || REG(8) != 2) continue;
        REG(0x70) = 0;
        fence();
        if (REG(0x70)) return 0;
        REG(0x70) = 1;
        REG(0x70) = 3;
        REG(0x14) = 0;
        unsigned features = REG(0x10);
        if ((features & (1<<5)) || !(features & (1<<9))) return 0;
        REG(0x14) = 1;
        if (!(REG(0x10) & 1)) return 0;
        REG(0x24) = 0;
        REG(0x20) = 1<<9; // FLUSH
        REG(0x24) = 1;
        REG(0x20) = 1;    // VERSION_1
        REG(0x70) = 11;
        if (!(REG(0x70) & 8)) return 0;
        REG(0x30) = 0;
        if (REG(0x34) < N || REG(0x44)) return 0;
        q = page_alloc();
        if (!q) return 0;
        q->desc[0] = (struct desc){(u64)&q->header, 16, NEXT, 1};
        q->desc[1] = (struct desc){(u64)q->data, SECTOR, NEXT, 2};
        q->desc[2] = (struct desc){(u64)&q->status, 1, DEVICE_WRITES, 0};
        q->avail.flags = 1;
        REG(0x38) = N;
        address(0x80,(u64)q->desc);
        address(0x90,(u64)&q->avail);
        address(0xa0,(u64)&q->used);
        fence();
        REG(0x44) = 1;
        REG(0x70) = 15;
        disk.sectors = REG(0x100) | ((u64)REG(0x104)<<32);
        return &disk;
    }
    return 0;
}
