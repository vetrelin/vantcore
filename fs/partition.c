#include "vfs.h"
#include "memory.h"
#include "kstring.h"

// Partition offsets are disk LBAs. VantFS references remain volume-relative.
typedef unsigned char byte;
typedef unsigned long long u64;
struct extent { u64 start, length; unsigned skip; };
enum { GPT_SLOTS = 128, ENTRY_SIZE = 128, ARRAY_SECTORS = GPT_SLOTS*ENTRY_SIZE/SECTOR };
_Static_assert(GPT_SLOTS*sizeof(struct extent) <= PAGE_SIZE, "partition scratch");

static unsigned le32(const byte *p)
{
    return p[0] | p[1]<<8 | p[2]<<16 | (unsigned)p[3]<<24;
}

static u64 le64(const byte *p)
{
    return le32(p) | (u64)le32(p+4)<<32;
}

// Validate the full table before exposing any volume, including entries
// belonging to other filesystems and entries beyond the mount limit.
static int add(struct extent *table, unsigned slot, u64 first, u64 size, u64 limit)
{
    if (!first || !size || first >= limit || size > limit-first) return 0;
    for (unsigned i = 0; i < slot; ++i) {
        struct extent p = table[i];
        if (p.length && first < p.start+p.length && p.start < first+size) return 0;
    }
    table[slot] = (struct extent){first,size,0};
    return 1;
}

static int header(const struct block *dev, u64 here, u64 other, byte *h)
{
    if (!dev->read(here,h) || le64(h) != 0x5452415020494645ULL ||
        le32(h+8) != 0x10000 || le32(h+12) != 92 || le32(h+20) ||
        le64(h+24) != here || le64(h+32) != other ||
        le32(h+80) != GPT_SLOTS || le32(h+84) != ENTRY_SIZE) return 0;
    unsigned saved = le32(h+16);
    memset(h+16,0,4);
    return crc32_update(0,h,92) == saved;
}

static int gpt(const struct block *dev, struct extent *table)
{
    byte a[SECTOR], b[SECTOR];
    u64 end = dev->sectors-1;
    if (end < 2*ARRAY_SECTORS+3 || !header(dev,1,end,a) || !header(dev,end,1,b))
        return 0;
    // Both headers must agree on usable LBAs, disk GUID and array CRC.
    for (unsigned i = 40; i < 72; ++i) if (a[i] != b[i]) return 0;
    u64 first = le64(a+40), last = le64(a+48);
    u64 primary = le64(a+72), backup = le64(b+72);
    unsigned expected = le32(a+88), crc = 0;
    if (expected != le32(b+88) || first > last || primary < 2 || primary >= first ||
        first-primary < ARRAY_SECTORS || backup <= last || backup > end-ARRAY_SECTORS)
        return 0;
    for (unsigned i = 0; i < ARRAY_SECTORS; ++i) {
        if (!dev->read(primary+i,a) || !dev->read(backup+i,b)) return 0;
        for (unsigned j = 0; j < SECTOR; ++j) if (a[j] != b[j]) return 0;
        crc = crc32_update(crc,a,SECTOR);
        for (unsigned j = 0; j < SECTOR; j += ENTRY_SIZE) {
            const byte *p = a+j;
            if (!le64(p) && !le64(p+8)) continue;
            u64 start = le64(p+32), stop = le64(p+40);
            unsigned slot = (i*SECTOR+j)/ENTRY_SIZE;
            if (start < first || stop > last || stop < start ||
                !add(table,slot,start,stop-start+1,last+1)) return 0;
            // Do not automount entries marked read-only, hidden or no-automount.
            table[slot].skip = !!(le64(p+48) & 0xd000000000000002ULL);
        }
    }
    return crc == expected ? GPT_SLOTS : 0;
}

static int partitions(const struct block *dev, const byte *mbr, struct extent *table)
{
    int protective = 0, used = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const byte *p = mbr+446+16*i;
        unsigned type = p[4], start = le32(p+8), length = le32(p+12);
        if (!type && !start && !length) continue;
        if (!type || (p[0] && p[0] != 0x80) || type == 5 || type == 0x0f || type == 0x85)
            return 0;
        if (!add(table,i,start,length,dev->sectors)) return 0;
        ++used;
        if (type == 0xee) {
            u64 span = dev->sectors-1;
            if (start != 1 || length != (span > 0xffffffffULL ? 0xffffffffULL : span))
                return 0;
            protective = 1;
        }
    }
    if (!protective) return 4;
    if (used != 1) return 0;
    memset(table,0,PAGE_SIZE);
    return gpt(dev,table);
}

int vfs_mount_disk(const struct block *dev)
{
    byte sector[SECTOR];
    vantfs_unmount_all();
    vfs_mount(0);
    if (!dev->sectors || !dev->read(0,sector)) return 0;
    // Either raw root can survive independently. The final reference in
    // sector zero can coincidentally end in the MBR signature.
    int signature = sector[510] == 0x55 && sector[511] == 0xaa;
    if (!signature || le32(sector) == 0x35534656 || le32(sector) == 0x36534656)
        return vfs_mount(vantfs_attach(0,dev,0,dev->sectors));
    byte second[SECTOR];
    if (dev->sectors < 2 || !dev->read(1,second)) return 0;
    if ((le32(second) == 0x35534656 || le32(second) == 0x36534656) && le32(second+12) == dev->sectors)
        return vfs_mount(vantfs_attach(0,dev,0,dev->sectors));
    struct extent *table = page_alloc();
    if (!table) return 0;
    int slots = partitions(dev,sector,table), mounted = 0;
    for (int i = 0; i < slots && mounted < MAX_VOLUMES; ++i) {
        struct extent p = table[i];
        if (p.length && !p.skip && vfs_add_partition(dev,i+1,p.start,p.length)) ++mounted;
    }
    page_free(table);
    return mounted != 0;
}
