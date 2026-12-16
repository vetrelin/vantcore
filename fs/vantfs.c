#include "vfs.h"
#include "memory.h"

// VantFS v2. Each on-disk structure occupies one little-endian sector.
// A reference checks the next sector with CRC32 (IEEE).
enum { MAGIC = 0x32534656, GROUPS = 60, SLOTS = 32, LIMIT = GROUPS*SLOTS,
       FAN = 64, TOP = 31, MAX_BYTES = TOP*FAN*FAN*SECTOR,
       MAP_BITS = PAGE_SIZE*8, MAPS = 4 };
struct ref { unsigned block, crc; };
struct root {
    unsigned magic, crc, generation, sectors, reserved[4];
    struct ref group[GROUPS];
};
struct slot { unsigned short parent, type; unsigned hash; struct ref inode; };
struct group { struct slot item[SLOTS]; };
struct inode { char name[256]; unsigned size, flags; struct ref data[TOP]; };
struct index { struct ref child[FAN]; };
_Static_assert(sizeof(struct root) == SECTOR && sizeof(struct group) == SECTOR &&
               sizeof(struct inode) == SECTOR && sizeof(struct index) == SECTOR,
               "VantFS sector layout");

static const struct block *disk;
static struct root root;
static struct group *cache[(GROUPS+7)/8];
static unsigned char *map[MAPS];
static unsigned bank, available, count, cursor, readonly;
static int device_error;

static unsigned crc32(const void *src, unsigned len)
{
    const unsigned char *p = src;
    unsigned c = ~0u;
    while (len--) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = (c >> 1) ^ (0xedb88320u & -(c & 1));
    }
    return ~c;
}

static void clear(void *ptr, unsigned len)
{
    unsigned char *p = ptr;
    while (len--) *p++ = 0;
}

static void copy(void *dst, const void *src, unsigned len)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (len--) *d++ = *s++;
}

static unsigned hash(const char *s)
{
    unsigned n = 0;
    while (s[n]) ++n;
    return crc32(s,n);
}

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static struct group *group(unsigned i)
{
    return cache[i/8] ? &cache[i/8][i%8] : 0;
}

static struct slot *slot(unsigned n)
{
    struct group *g = group((n-1)/SLOTS);
    return g ? &g->item[(n-1)%SLOTS] : 0;
}

static int kind(unsigned n)
{
    if (!n) return DIR_NODE;
    struct slot *s = slot(n);
    return s ? s->type : 0;
}

static unsigned parent(unsigned n) { return n ? slot(n)->parent : 0; }

static int mark(unsigned b, int take)
{
    if (b < 2 || b >= root.sectors) return 0;
    unsigned char *p = &map[b/MAP_BITS][b%MAP_BITS/8];
    unsigned mask = 1u << (b%8);
    if (!!(*p & mask) == take) return 0;
    *p ^= mask;
    if (take) --available;
    else ++available;
    return 1;
}

static int load(struct ref r, void *data)
{
    if (r.block < 2 || r.block >= root.sectors) return 0;
    if (!disk->read(r.block,data)) { device_error = 1; return 0; }
    return r.crc == crc32(data,SECTOR);
}

static int lookup(unsigned dir, const char *name)
{
    unsigned key = hash(name);
    struct inode node;
    for (unsigned n = 1; n <= LIMIT; ++n) {
        struct slot *s = slot(n);
        if (!s || !s->type || s->parent != dir || s->hash != key) continue;
        if (!load(s->inode,&node)) return IO_ERROR;
        if (equal(node.name,name)) return n;
    }
    return NOT_FOUND;
}

static int name(unsigned n, char *out)
{
    struct inode node;
    if (!load(slot(n)->inode,&node)) return IO_ERROR;
    copy(out,node.name,sizeof node.name);
    return 0;
}

static int size(unsigned n)
{
    struct inode node;
    if (!load(slot(n)->inode,&node)) return IO_ERROR;
    return node.size;
}

static int list(unsigned dir, emit_fn emit)
{
    char buf[256];
    for (unsigned n = 1; n <= LIMIT; ++n) {
        if (!kind(n) || parent(n) != dir) continue;
        if (name(n,buf) < 0) return IO_ERROR;
        emit(buf,kind(n));
    }
    return 0;
}

// At mount, validate the entire reachable tree and detect aliased blocks.
// After unlink/truncate, the same bounded traversal releases the old tree.
static int walk(struct ref *refs, unsigned length, unsigned blocks, unsigned span, int take)
{
    struct index page;
    for (unsigned i = 0; i < length; ++i) {
        struct ref r = refs[i];
        if (!blocks) {
            if (r.block || r.crc) return 0;
            continue;
        }
        unsigned used = blocks < span ? blocks : span;
        if (!mark(r.block,take)) return 0;
        if ((take || span > 1) && !load(r,&page)) return 0;
        if (span > 1 && !walk(page.child,FAN,used,span/FAN,take)) return 0;
        blocks -= used;
    }
    return !blocks;
}

static int tree(struct inode *node, int take)
{
    return walk(node->data,TOP,(node->size+SECTOR-1)/SECTOR,FAN*FAN,take);
}

static int valid_name(const char *s)
{
    if (!*s || s[255] || equal(s,".") || equal(s,"..")) return 0;
    for (; *s; ++s) if (*s <= ' ' || *s > '~' || *s == '/') return 0;
    return 1;
}

static void reset(void)
{
    for (unsigned i = 0; i < (GROUPS+7)/8; ++i) {
        if (cache[i]) page_free(cache[i]);
        cache[i] = 0;
    }
    for (unsigned i = 0; i < MAPS; ++i) {
        if (map[i]) page_free(map[i]);
        map[i] = 0;
    }
}

static int prepare(unsigned i)
{
    if (!cache[i/8]) cache[i/8] = page_alloc();
    return cache[i/8] != 0;
}

static int validate(void)
{
    count = 0;
    available = root.sectors - 2;
    cursor = 2;
    for (unsigned i = 0; i*MAP_BITS < root.sectors; ++i)
        if (!(map[i] = page_alloc())) { device_error = 1; return 0; }
    for (unsigned i = 0; i < GROUPS; ++i) {
        struct ref r = root.group[i];
        if (!r.block && !r.crc) continue;
        if (!prepare(i)) { device_error = 1; return 0; }
        if (!mark(r.block,1) || !load(r,group(i))) return 0;
    }
    for (unsigned n = 1; n <= LIMIT; ++n) {
        struct slot *s = slot(n);
        if (!s) continue;
        if (!s->type) {
            if (s->parent || s->hash || s->inode.block || s->inode.crc) return 0;
            continue;
        }
        if (s->type > DIR_NODE) return 0;
        unsigned p = s->parent;
        for (unsigned depth = 0; p; ++depth) {
            if (p > LIMIT || depth >= LIMIT || kind(p) != DIR_NODE) return 0;
            p = parent(p);
        }
        struct inode node;
        if (!mark(s->inode.block,1) || !load(s->inode,&node) ||
            !valid_name(node.name) || s->hash != hash(node.name) ||
            lookup(s->parent,node.name) != (int)n || node.flags ||
            node.size > MAX_BYTES || (s->type == DIR_NODE && node.size) ||
            !tree(&node,1)) return 0;
        ++count;
    }
    return 1;
}

// A single write spans at most nine data sectors, two indices per level,
// one inode and one group. Until the root is durable, keep all old blocks.
struct transaction { unsigned used, added[16], retired[16]; };

static int stage(struct transaction *tx, struct ref *r, const void *data)
{
    if (!available || tx->used == 16) return FULL;
    while (!mark(cursor,1))
        if (++cursor == root.sectors) cursor = 2;
    tx->added[tx->used] = cursor;
    tx->retired[tx->used++] = r->block;
    r->block = cursor;
    r->crc = crc32(data,SECTOR);
    return disk->write(cursor,data) ? 0 : IO_ERROR;
}

static int cancel(struct transaction *tx, int error)
{
    while (tx->used) mark(tx->added[--tx->used],0);
    return error;
}

static unsigned checksum(struct root *r)
{
    unsigned saved = r->crc;
    r->crc = 0;
    unsigned crc = crc32(r,SECTOR);
    r->crc = saved;
    return crc;
}

static int publish(struct transaction *tx, unsigned n, struct slot value)
{
    unsigned i = (n-1)/SLOTS;
    struct group next;
    copy(&next,group(i),SECTOR);
    next.item[(n-1)%SLOTS] = value;
    struct root header;
    copy(&header,&root,SECTOR);
    // Reserve room for unlink even when a write fills the volume.
    if (value.type && available < 1u + !header.group[i].block)
        return cancel(tx,FULL);
    unsigned live = 0;
    for (unsigned j = 0; j < SLOTS; ++j) live += !!next.item[j].type;
    unsigned empty = 0;
    int rc = 0;
    if (live) rc = stage(tx,&header.group[i],&next);
    else {
        empty = header.group[i].block;
        header.group[i] = (struct ref){0};
    }
    if (rc < 0 || !disk->flush()) return cancel(tx,rc < 0 ? rc : IO_ERROR);
    ++header.generation;
    header.crc = checksum(&header);
    if (!disk->write(bank^1,&header) || !disk->flush()) {
        // The commit may have reached disk. Quarantine both versions until reboot.
        readonly = 1;
        return IO_ERROR;
    }
    bank ^= 1;
    count += !!value.type - !!kind(n);
    copy(&root,&header,SECTOR);
    *slot(n) = value;
    if (empty) mark(empty,0);
    while (tx->used) {
        unsigned b = tx->retired[--tx->used];
        if (b) mark(b,0);
    }
    return 0;
}

static int read_file(unsigned n, unsigned off, void *dst, unsigned len)
{
    struct inode node;
    if (!load(slot(n)->inode,&node)) return IO_ERROR;
    if (off >= node.size) return 0;
    if (len > node.size-off) len = node.size-off;
    unsigned done = 0;
    while (done < len) {
        unsigned b = off/SECTOR, pos = off%SECTOR;
        struct index page;
        unsigned char buf[SECTOR];
        if (!load(node.data[b/(FAN*FAN)],&page) ||
            !load(page.child[b/FAN%FAN],&page) ||
            !load(page.child[b%FAN],buf)) return IO_ERROR;
        unsigned part = SECTOR-pos;
        if (part > len-done) part = len-done;
        copy((char *)dst+done,buf+pos,part);
        done += part;
        off += part;
    }
    return done;
}

static int edit(struct transaction *tx, struct ref *r, unsigned span,
                unsigned off, const unsigned char *src, unsigned len)
{
    struct index page;
    if (!r->block) clear(&page,SECTOR);
    else if (!load(*r,&page)) return IO_ERROR;
    if (span == SECTOR) copy((char *)&page+off,src,len);
    else {
        unsigned width = span/FAN;
        while (len) {
            unsigned part = width-off%width;
            if (part > len) part = len;
            int rc = edit(tx,&page.child[off/width],width,off%width,src,part);
            if (rc < 0) return rc;
            off += part;
            src += part;
            len -= part;
        }
    }
    return stage(tx,r,&page);
}

static int update(unsigned n, struct slot s, struct inode *node, unsigned off,
                  const unsigned char *data, unsigned len)
{
    if (off > node->size) return BAD_PATH;
    if (len > PAGE_SIZE || len > MAX_BYTES-off) return FULL;
    if (off+len > node->size) node->size = off+len;
    struct transaction tx;
    tx.used = 0;
    unsigned width = FAN*FAN*SECTOR;
    while (len) {
        unsigned part = width-off%width;
        if (part > len) part = len;
        int rc = edit(&tx,&node->data[off/width],width,off%width,data,part);
        if (rc < 0) return cancel(&tx,rc);
        data += part;
        off += part;
        len -= part;
    }
    int rc = stage(&tx,&s.inode,node);
    if (rc < 0) return cancel(&tx,rc);
    return publish(&tx,n,s);
}

static int write_file(unsigned n, unsigned off, const void *data, unsigned len, int truncate)
{
    if (readonly) return READ_ONLY;
    struct inode node, old;
    if (!load(slot(n)->inode,&node)) return IO_ERROR;
    if (truncate) {
        copy(&old,&node,SECTOR);
        clear(node.data,sizeof node.data);
        node.size = 0;
    }
    int rc = update(n,*slot(n),&node,off,data,len);
    if (rc < 0) return rc;
    if (truncate && !tree(&old,0)) readonly = 1;
    return len;
}

static int create(unsigned dir, const char *name, unsigned type, const void *data, unsigned len)
{
    if (readonly) return READ_ONLY;
    unsigned n = 1;
    while (n <= LIMIT && kind(n)) ++n;
    if (n > LIMIT || !prepare((n-1)/SLOTS)) return FULL;
    struct inode node;
    clear(&node,sizeof node);
    for (unsigned i = 0; name[i]; ++i) node.name[i] = name[i];
    struct slot s = {dir,type,hash(name),{0,0}};
    int rc = update(n,s,&node,0,data,len);
    return rc < 0 ? rc : (int)n;
}

static int remove_node(unsigned n)
{
    if (readonly) return READ_ONLY;
    for (unsigned i = 1; i <= LIMIT; ++i)
        if (kind(i) && parent(i) == n) return BUSY;
    struct inode old;
    unsigned block = slot(n)->inode.block;
    if (!load(slot(n)->inode,&old)) return IO_ERROR;
    struct transaction tx;
    tx.used = 0;
    int rc = publish(&tx,n,(struct slot){0});
    if (rc < 0) return rc;
    mark(block,0);
    if (!tree(&old,0)) readonly = 1;
    return 0;
}

static void info(struct fs_info *s)
{
    *s = (struct fs_info){root.sectors,available,count,LIMIT,root.generation,readonly};
}

static const struct fs_ops ops = {
    info,lookup,create,remove_node,size,kind,parent,name,list,read_file,write_file
};

const struct fs_ops *vantfs_mount(const struct block *dev)
{
    reset();
    disk = dev;
    if (dev->sectors < 8 || dev->sectors > MAP_BITS*MAPS) return 0;
    struct root h[2];
    int ok[2];
    for (unsigned i = 0; i < 2; ++i) {
        if (!disk->read(i,&h[i])) return 0;
        ok[i] = h[i].magic == MAGIC && h[i].sectors == dev->sectors &&
                h[i].crc == checksum(&h[i]) && !(h[i].reserved[0] | h[i].reserved[1] |
                h[i].reserved[2] | h[i].reserved[3]);
    }
    bank = ok[1] && (!ok[0] || (int)(h[1].generation-h[0].generation) > 0);
    device_error = 0;
    readonly = !ok[bank^1];
    for (unsigned i = 0; i < 2 && ok[bank]; ++i) {
        copy(&root,&h[bank],SECTOR);
        if (validate()) return &ops;
        reset();
        if (device_error) break;
        bank ^= 1;
        readonly = 1;
    }
    return 0;
}
