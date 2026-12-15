#include "vfs.h"
#include "memory.h"

// Little-endian VantFS v1. Node 0 is the implicit root directory.
enum { NODES = 64, FIRST = 16, MAGIC = 0x31534656 };
struct entry {
    unsigned type, parent, start, size;
    char name[48];
};
struct catalog {
    unsigned magic, checksum, generation, reserved[13];
    struct entry entries[NODES-1];
};
_Static_assert(sizeof(struct catalog) == PAGE_SIZE, "catalog layout");
static struct catalog *active;
static const struct block *disk;
static unsigned slot;
static int offline;
#define NODE(n) (active->entries[(n)-1])

static unsigned checksum(const struct catalog *c)
{
    const unsigned char *p = (const unsigned char *)c;
    unsigned h = 0;
    for (unsigned i = 8; i < PAGE_SIZE; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

static unsigned blocks(unsigned n) { return n/SECTOR + !!(n%SECTOR); }
static int same(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static int valid(const struct catalog *c)
{
    if (c->magic != MAGIC || c->checksum != checksum(c)) return 0;
    const struct entry *e = c->entries;
    for (unsigned i = 0; i < NODES-1; ++i) {
        const struct entry *a = e+i;
        if (!a->type) continue;
        if (a->type > DIR_NODE || !a->name[0] || a->name[47]) return 0;
        for (const char *s = a->name; *s; ++s)
            if (*s <= ' ' || *s > '~' || *s == '/') return 0;
        if (same(a->name,".") || same(a->name,"..")) return 0;
        unsigned p = a->parent;
        for (unsigned depth = 0; p; ++depth) {
            if (depth >= NODES || p >= NODES || e[p-1].type != DIR_NODE) return 0;
            p = e[p-1].parent;
        }
        if (a->type == DIR_NODE && a->size) return 0;
        if (a->size && (a->start < FIRST || a->start+blocks(a->size) > disk->sectors))
            return 0;
        for (unsigned j = 0; j < i; ++j) {
            const struct entry *b = e+j;
            if (!b->type) continue;
            if (a->parent == b->parent && same(a->name,b->name)) return 0;
            if (a->size && b->size && a->start < b->start+blocks(b->size)
                && b->start < a->start+blocks(a->size)) return 0;
        }
    }
    return 1;
}

// Publish the new metadata only after the payload is durable. Header last.
static int commit(struct catalog *next)
{
    next->generation = active->generation+1;
    next->checksum = checksum(next);
    for (int i = 7; i >= 0; --i)
        if (!disk->write((1-slot)*8+i, (char *)next+i*SECTOR)) goto fail;
    if (!disk->flush()) goto fail;
    page_free(active);
    active = next;
    slot ^= 1;
    return 0;
fail:
    offline = 1;
    page_free(next);
    return IO_ERROR;
}

static struct catalog *clone_catalog(void)
{
    struct catalog *c = page_alloc();
    if (c) for (unsigned i = 0; i < PAGE_SIZE; ++i)
        ((unsigned char *)c)[i] = ((unsigned char *)active)[i];
    return c;
}

static int lookup(unsigned parent, const char *name)
{
    for (unsigned i = 1; i < NODES; ++i)
        if (NODE(i).type && NODE(i).parent == parent && same(name,NODE(i).name))
            return i;
    return NOT_FOUND;
}

static int create(unsigned parent, const char *name, unsigned type)
{
    if (offline) return IO_ERROR;
    unsigned i = 1;
    while (i < NODES && NODE(i).type) ++i;
    if (i == NODES) return FULL;
    struct catalog *next = clone_catalog();
    if (!next) return FULL;
    struct entry *a = &next->entries[i-1];
    a->parent = parent;
    a->type = type;
    a->size = a->start = 0;
    for (unsigned k = 0; k < sizeof a->name; ++k)
        a->name[k] = *name ? *name++ : 0;
    return commit(next) ? IO_ERROR : (int)i;
}

static int remove_node(unsigned n)
{
    if (offline) return IO_ERROR;
    for (unsigned i = 1; i < NODES; ++i)
        if (NODE(i).type && NODE(i).parent == n) return BUSY;
    struct catalog *next = clone_catalog();
    if (!next) return FULL;
    next->entries[n-1].type = 0;
    return commit(next);
}

static unsigned size(unsigned n) { return NODE(n).size; }
static int kind(unsigned n) { return n ? (int)NODE(n).type : DIR_NODE; }
static unsigned parent(unsigned n) { return n ? NODE(n).parent : 0; }
static const char *name(unsigned n) { return n ? NODE(n).name : ""; }
static void list(unsigned n, emit_fn emit)
{
    for (unsigned i = 1; i < NODES; ++i)
        if (NODE(i).type && NODE(i).parent == n) emit(name(i),kind(i));
}

static int read_data(unsigned n, unsigned off, void *buf, unsigned len)
{
    if (offline) return IO_ERROR;
    struct entry *e = &NODE(n);
    if (off >= e->size) return 0;
    if (len > e->size-off) len = e->size-off;
    unsigned char tmp[SECTOR];
    for (unsigned k = 0; k < len;) {
        if (!disk->read(e->start+off/SECTOR,tmp)) return IO_ERROR;
        unsigned j = off%SECTOR;
        while (j < SECTOR && k < len) {
            ((unsigned char *)buf)[k++] = tmp[j++];
            ++off;
        }
    }
    return len;
}

static unsigned find_space(unsigned need)
{
    unsigned start = FIRST;
    for (;;) {
        if (start+need > disk->sectors) return 0;
        unsigned i;
        for (i = 1; i < NODES; ++i) {
            const struct entry *e = &NODE(i);
            unsigned end = e->start + blocks(e->size);
            if (e->type && e->size && start < end && e->start < start+need) {
                start = end;
                break;
            }
        }
        if (i == NODES) return start;
    }
}

static int write_data(unsigned n, unsigned off, const void *buf, unsigned len, int truncate)
{
    if (offline) return IO_ERROR;
    struct entry *old = &NODE(n);
    if (len > 0x7fffffffU || off > 0x7fffffffU-len) return FULL;
    if (!len && !truncate) return 0;
    unsigned size = off+len;
    if (!truncate && size < old->size) size = old->size;
    unsigned start = size ? find_space(blocks(size)) : 0;
    if (size && !start) return FULL;
    unsigned char tmp[SECTOR];
    for (unsigned i = 0; i < blocks(size); ++i) {
        unsigned base = i*SECTOR;
        if (!truncate && base < old->size && !disk->read(old->start+i,tmp)) return IO_ERROR;
        for (unsigned j = 0; j < SECTOR; ++j) {
            unsigned k = base+j;
            if (k >= off && k < off+len) tmp[j] = ((const unsigned char *)buf)[k-off];
            else if (truncate || k >= old->size) tmp[j] = 0;
        }
        if (!disk->write(start+i,tmp)) return IO_ERROR;
    }
    if (!disk->flush()) return IO_ERROR;
    struct catalog *next = clone_catalog();
    if (!next) return FULL;
    next->entries[n-1].size = size;
    next->entries[n-1].start = start;
    return commit(next) ? IO_ERROR : (int)len;
}

static const struct fs_ops ops = {
    .lookup = lookup, .create = create, .remove = remove_node, .size = size,
    .kind = kind, .parent = parent, .name = name, .list = list,
    .read = read_data, .write = write_data
};

const struct fs_ops *vantfs_mount(const struct block *dev)
{
    if (!dev || dev->sectors <= FIRST || dev->sectors > 0x7fffffffUL) return 0;
    disk = dev;
    for (unsigned s = 0; s < 2; ++s) {
        struct catalog *c = page_alloc();
        if (!c) return 0;
        unsigned i;
        for (i = 0; i < 8; ++i)
            if (!disk->read(s*8+i,(char *)c+i*SECTOR)) break;
        if (i != 8) {
            page_free(c);
            if (active) page_free(active);
            active = 0;
            return 0;
        }
        if (valid(c) &&
            (!active || (int)(c->generation-active->generation) > 0)) {
            if (active) page_free(active);
            active = c;
            slot = s;
        } else page_free(c);
    }
    return active ? &ops : 0;
}
