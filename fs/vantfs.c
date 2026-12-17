#include "vfs.h"
#include "memory.h"
#include "trap.h"
#include "kstring.h"

// VantFS v5 and v6. Each on-disk structure occupies one little-endian sector.
// A reference checks the next sector with CRC32 (IEEE).
enum { V5 = 0x35534656, V6 = 0x36534656, DIRECT = 32, ROOTS = 60, GROUPS = DIRECT+(ROOTS-DIRECT)*64, SLOTS = 32, LIMIT = GROUPS*SLOTS,
       FAN = 64, TOP = 31, V5_BYTES = TOP*FAN*FAN*SECTOR, V6_BYTES = 1u << 30,
       MAP_BITS = PAGE_SIZE*8, MAPS = 64, V6_MAPS = 512 };
struct ref { unsigned block, crc; };
struct root {
    unsigned magic, crc, generation, sectors, reserved[4];
    struct ref group[ROOTS];
};
struct slot { unsigned short parent, type; unsigned hash; struct ref inode; };
struct group { struct slot item[SLOTS]; };
enum { INLINE_BYTES = TOP * sizeof(struct ref) };
struct inode {
    char name[216];
    struct ref long_name;
    struct attributes attr;
    unsigned size, flags;
    union { struct ref data[TOP]; unsigned char bytes[INLINE_BYTES]; };
};
struct index { struct ref child[FAN]; };
_Static_assert(sizeof(struct root) == SECTOR && sizeof(struct group) == SECTOR &&
               sizeof(struct inode) == SECTOR && sizeof(struct index) == SECTOR,
               "VantFS sector layout");


// A single optional page accelerates large directories. Links use node
// numbers, so neither the cache layout nor the on-disk slots need pointers.
enum { BUCKETS = 128, INDEX_THRESHOLD = 64 };
struct directory_index { unsigned short head[BUCKETS], next[1920]; };
_Static_assert(sizeof(struct directory_index) == PAGE_SIZE, "directory index");

// Clean sectors only. Mount validation must always observe the device.
enum { PER_PAGE = PAGE_SIZE / SECTOR, CACHE_PAGES = 4, LINES = CACHE_PAGES * PER_PAGE };
_Static_assert(LINES <= 32, "clock bitmap");

struct volume {
    unsigned long start, length;
    const struct block *disk;
    struct root root;
    struct group *cache[(GROUPS+7)/8];
    unsigned char *map[MAPS];
    unsigned char **extended;
    unsigned high, bank, available, count, cursor, readonly;
    int device_error;
    struct directory_index *names;
    unsigned short *chains[(LIMIT-1920+2047)/2048];
    unsigned char *buffers[CACHE_PAGES];
    struct ref tags[LINES];
    struct cache_stats stats;
    unsigned hand, recent;
};
_Static_assert(sizeof(struct volume) <= PAGE_SIZE, "volume state");

// Filesystem operations are serialized on the single hart. VFS selects the
// context at path resolution and again on every descriptor operation.
static struct volume primary, *vol = &primary;
static struct volume *volumes[MAX_VOLUMES] = {&primary};

void vantfs_select(unsigned index)
{
    vol = volumes[index];
}

static int read_sector(unsigned sector, void *data)
{
    return sector < vol->length && vol->disk->read(vol->start+sector,data);
}

static int write_sector(unsigned sector, const void *data)
{
    return sector < vol->length && vol->disk->write(vol->start+sector,data);
}

static unsigned short *chain(unsigned n)
{
    if (n <= 1920) return &vol->names->next[n-1];
    unsigned i = n-1921;
    return &vol->chains[i/2048][i%2048];
}

static void drop_index(void)
{
    if (vol->names) page_free(vol->names);
    vol->names = 0;
    for (unsigned i = 0; i < sizeof vol->chains/sizeof vol->chains[0]; ++i) {
        if (vol->chains[i]) page_free(vol->chains[i]);
        vol->chains[i] = 0;
    }
}

static unsigned crc32(const void *src, unsigned len)
{
    return crc32_update(0,src,len);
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
    return vol->cache[i/8] ? &vol->cache[i/8][i%8] : 0;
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

static unsigned max_bytes(void)
{
    return vol->root.magic == V6 ? V6_BYTES : V5_BYTES;
}

// Keep the first GiB on the v5 fast path. Higher regions share one
// pointer page, allocated only when a sector there becomes live.
_Static_assert((V6_MAPS-MAPS)*sizeof(void *) <= PAGE_SIZE, "extended maps");
static int mark(unsigned b, int take)
{
    if (b < 2 || b >= vol->root.sectors) return 0;
    unsigned i = b/MAP_BITS;
    unsigned char **entry;
    if (i < MAPS) entry = &vol->map[i];
    else {
        if (!vol->extended && take) vol->extended = page_alloc();
        if (!vol->extended) { vol->device_error = 1; return 0; }
        entry = &vol->extended[i-MAPS];
    }
    if (!*entry && take) *entry = page_alloc();
    if (!*entry) { vol->device_error = 1; return 0; }
    unsigned char *p = *entry + b%MAP_BITS/8;
    unsigned mask = 1u << (b%8);
    if (!!(*p & mask) == take) return 0;
#ifdef VANTFS_TEST
    // A native test can model a second owner without changing either disk format.
    extern int vantfs_test_retained(unsigned block);
    if (!take && vantfs_test_retained(b)) return 1;
#endif
    *p ^= mask;
    if (take) --vol->available;
    else ++vol->available;
    return 1;
}

struct cache_stats vantfs_cache_stats(void) { return vol->stats; }

static void release_buffers(void)
{
    while (vol->stats.pages) page_free(vol->buffers[--vol->stats.pages]);
    memset(vol->tags,0,sizeof vol->tags);
    vol->hand = vol->recent = 0;
}

void vantfs_cache_clear(int enabled)
{
    release_buffers();
    vol->stats = (struct cache_stats){.enabled = enabled};
}

static void *sector_buffer(unsigned i)
{
    return vol->buffers[i/PER_PAGE] + (i%PER_PAGE)*SECTOR;
}

static void remember(struct ref r, const void *data)
{
    unsigned n = vol->stats.pages * PER_PAGE;
    unsigned i = 0;
    while (i < n && vol->tags[i].block) ++i;
    if (i == n && vol->stats.pages < CACHE_PAGES && free_pages() > 16) {
        void *p = page_alloc();
        if (p) {
            vol->buffers[vol->stats.pages++] = p;
            n += PER_PAGE;
        }
    }
    if (!n) return;
    if (i == n) {
        // Clock gives recently reused sectors a second chance.
        while (vol->recent & (1u << vol->hand)) {
            vol->recent &= ~(1u << vol->hand);
            vol->hand = (vol->hand+1)%n;
        }
        i = vol->hand;
        vol->hand = (vol->hand+1)%n;
        ++vol->stats.evictions;
    }
    memcpy(sector_buffer(i),data,SECTOR);
    vol->tags[i] = r;
    vol->recent &= ~(1u << i);
}

static int load(struct ref r, void *data)
{
    if (r.block < 2 || r.block >= vol->root.sectors) return 0;
    for (unsigned i = 0; i < vol->stats.pages*PER_PAGE; ++i) {
        if (vol->tags[i].block != r.block) continue;
        if (vol->tags[i].crc != r.crc) return 0;
        memcpy(data,sector_buffer(i),SECTOR);
        vol->recent |= 1u << i;
        ++vol->stats.hits;
        return 1;
    }
    ++vol->stats.misses;
    if (!read_sector(r.block,data)) { vol->device_error = 1; return 0; }
    if (r.crc != crc32(data,SECTOR)) return 0;
    if (vol->stats.enabled) remember(r,data);
    return 1;
}

static unsigned bucket(unsigned dir, unsigned key)
{
    return (key ^ dir) % BUCKETS;
}

static void link_name(unsigned n)
{
    struct slot *s = slot(n);
    unsigned b = bucket(s->parent,s->hash);
    if (n > 1920) {
        unsigned i = (n-1921)/2048;
        if (!vol->chains[i] && !(vol->chains[i] = page_alloc())) { drop_index(); return; }
    }
    *chain(n) = vol->names->head[b];
    vol->names->head[b] = n;
}

// During mount, only nodes through end have been checked. A missing
// optional index leaves find_before on the linear scan.
static void added(unsigned n, unsigned end)
{
    if (n > vol->high) vol->high = n;
    ++vol->count;
    if (vol->names) link_name(n);
    else if (vol->count == INDEX_THRESHOLD && (vol->names = page_alloc())) {
        for (unsigned j = 1; vol->names && j <= end; ++j)
            if (kind(j)) link_name(j);
    }
}

static void removed(unsigned n)
{
    --vol->count;
    if (!vol->names) return;
    if (vol->count < INDEX_THRESHOLD/2) {
        drop_index();
        return;
    }
    struct slot *s = slot(n);
    unsigned short *p = &vol->names->head[bucket(s->parent,s->hash)];
    while (*p && *p != n) p = chain(*p);
    if (*p) *p = *chain(n);
}

static int read_name(const struct inode *node, char *out)
{
    if (!node->long_name.block) {
        if (node->long_name.crc || node->name[215]) return 0;
        memcpy(out,node->name,sizeof node->name);
        return 1;
    }
    char sector[SECTOR];
    if (!load(node->long_name,sector) || sector[255]) return 0;
    for (unsigned i = 0; i < sizeof node->name; ++i)
        if (node->name[i] || !sector[i]) return 0;
    memcpy(out,sector,256);
    return 1;
}

static int find_before(unsigned dir, const char *name, unsigned end)
{
    unsigned key = hash(name);
    struct inode node;
    unsigned first = vol->names ? vol->names->head[bucket(dir,key)] : 1;
    for (unsigned n = first; n && n < end; n = vol->names ? *chain(n) : n+1) {
        struct slot *s = slot(n);
        if (!s || !s->type || s->parent != dir || s->hash != key) continue;
        char candidate[256];
        if (!load(s->inode,&node) || !read_name(&node,candidate)) return IO_ERROR;
        if (equal(candidate,name)) return n;
    }
    return NOT_FOUND;
}

static int lookup(unsigned dir, const char *name)
{
    return find_before(dir,name,vol->high+1);
}

// File operations require an occupied slot. During mount a symlink can
// be read before the high-water node number has been established.
static int load_inode(unsigned n, struct inode *node, struct slot *copy)
{
    if (!n || n > LIMIT) return BAD_PATH;
    struct slot *s = slot(n);
    if (!s || !s->type) return NOT_FOUND;
    if (copy) *copy = *s;
    return load(s->inode,node) ? 0 : IO_ERROR;
}

static int name(unsigned n, char *out)
{
    struct inode node;
    int rc = load_inode(n,&node,0);
    if (rc < 0) return rc;
    return read_name(&node,out) ? 0 : IO_ERROR;
}

static int stat_node(unsigned n, struct file_stat *out)
{
    out->id = n;
    if (!n) {
        out->type = DIR_NODE;
        out->size = 0;
        out->attr = (struct attributes){.mode=0755};
        return 0;
    }
    struct inode node;
    struct slot s;
    int rc = load_inode(n,&node,&s);
    if (rc < 0) return rc;
    out->type = s.type;
    out->size = node.size;
    out->attr = node.attr;
    return 0;
}

static int list(unsigned dir, emit_fn emit)
{
    char buf[256];
    for (unsigned n = 1; n <= vol->high; ++n) {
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

// File length determines the representation. A reference covers either
// one sector or up to three index levels. Empty files have zero payload.
static unsigned span(unsigned bytes)
{
    if (bytes <= INLINE_BYTES) return 0;
    if (bytes <= TOP*SECTOR) return SECTOR;
    if (bytes <= TOP*FAN*SECTOR) return FAN*SECTOR;
    if (bytes <= V5_BYTES) return FAN*FAN*SECTOR;
    return FAN*FAN*FAN*SECTOR;
}

static int tree(struct inode *node, int take)
{
    unsigned width = span(node->size);
    if (!width) {
        for (unsigned i = node->size; i < INLINE_BYTES; ++i)
            if (node->bytes[i]) return 0;
        return 1;
    }
    return walk(node->data,TOP,(node->size+SECTOR-1)/SECTOR,width/SECTOR,take);
}

static int valid_name(const char *s)
{
    if (!*s || s[255] || equal(s,".") || equal(s,"..")) return 0;
    for (; *s; ++s) if (*s <= ' ' || *s > '~' || *s == '/') return 0;
    return 1;
}

static void reset(void)
{
    drop_index();
    vol->high = 0;
    for (unsigned i = 0; i < (GROUPS+7)/8; ++i) {
        if (vol->cache[i]) page_free(vol->cache[i]);
        vol->cache[i] = 0;
    }
    if (vol->extended) {
        for (unsigned i = 0; i < V6_MAPS-MAPS; ++i)
            if (vol->extended[i]) page_free(vol->extended[i]);
        page_free(vol->extended);
        vol->extended = 0;
    }
    for (unsigned i = 0; i < MAPS; ++i) {
        if (vol->map[i]) page_free(vol->map[i]);
        vol->map[i] = 0;
    }
}

static int prepare(unsigned i)
{
    if (!vol->cache[i/8]) vol->cache[i/8] = page_alloc();
    return vol->cache[i/8] != 0;
}

static void trim_cache(unsigned i)
{
    unsigned first = i/8*8;
    for (unsigned j = first*SLOTS+1; j <= (first+8)*SLOTS; ++j)
        if (kind(j)) return;
    if (vol->cache[i/8]) page_free(vol->cache[i/8]);
    vol->cache[i/8] = 0;
}

static int read_file(unsigned n, unsigned off, void *dst, unsigned len);

static int valid_link(unsigned n, unsigned len)
{
    if (!len || len >= PATH_MAX_V) return 0;
    char target[PATH_MAX_V];
    if (read_file(n,0,target,len) != (int)len) return 0;
    for (unsigned i = 0; i < len; ++i)
        if (target[i] <= ' ' || target[i] > '~') return 0;
    return 1;
}

// All types and immediate parents have been checked. Use two temporary
// directory states in the private mount cache. A failed mount drops it.
#ifdef VANTFS_TEST
unsigned vantfs_parent_steps;
#endif
static int check_ancestry(void)
{
    enum { VISITING = LINK_NODE+1, CHECKED };
#ifdef VANTFS_TEST
    vantfs_parent_steps = 0;
#endif
    for (unsigned n = 1; n <= vol->high; ++n) {
        if (kind(n) != DIR_NODE) continue;
        unsigned p = n;
        while (p && kind(p) == DIR_NODE) {
            slot(p)->type = VISITING;
            p = parent(p);
#ifdef VANTFS_TEST
            ++vantfs_parent_steps;
#endif
        }
        if (p && kind(p) == VISITING) return 0;
        for (p = n; p && kind(p) == VISITING; p = parent(p))
            slot(p)->type = CHECKED;
    }
    for (unsigned n = 1; n <= vol->high; ++n)
        if (kind(n) == CHECKED) slot(n)->type = DIR_NODE;
    return 1;
}

static int validate(void)
{
    vol->count = 0;
    vol->available = vol->root.sectors - 2;
    vol->cursor = 2;
    for (unsigned i = 0; i < ROOTS; ++i) {
        struct ref r = vol->root.group[i];
        if (!r.block && !r.crc) continue;
        struct index index;
        unsigned base = i, length = 1;
        if (i >= DIRECT) {
            if (!mark(r.block,1) || !load(r,&index)) return 0;
            base = DIRECT+(i-DIRECT)*FAN;
            length = FAN;
        }
        for (unsigned j = 0; j < length; ++j) {
            struct ref item = length == 1 ? r : index.child[j];
            if (!item.block && !item.crc) continue;
            if (!prepare(base+j)) { vol->device_error = 1; return 0; }
            if (!mark(item.block,1) || !load(item,group(base+j))) return 0;
        }
    }
    for (unsigned n = 1; n <= LIMIT; ++n) {
        // Each absent directory page covers eight groups of empty slots.
        if (!group((n-1)/SLOTS)) {
            n += 8*SLOTS-1;
            continue;
        }
        struct slot *s = slot(n);
        if (!s->type) {
            if (s->parent || s->hash || s->inode.block || s->inode.crc) return 0;
            continue;
        }
        if (s->type > LINK_NODE) return 0;
        if (s->parent > LIMIT || kind(s->parent) != DIR_NODE) return 0;
        struct inode node;
        char label[256] = {0};
        if (!mark(s->inode.block,1) || !load(s->inode,&node) ||
            (node.long_name.block && !mark(node.long_name.block,1)) ||
            !read_name(&node,label) || !valid_name(label) || s->hash != hash(label) ||
            find_before(s->parent,label,n) != NOT_FOUND || node.flags ||
            node.attr.mode > 0777 || node.attr.reserved ||
            node.size > max_bytes() || (s->type == DIR_NODE && node.size) ||
            !tree(&node,1) || (s->type == LINK_NODE && !valid_link(n,node.size))) return 0;
        added(n,n);
    }
    return check_ancestry();
}

// A single write spans at most nine data sectors, two indices per level,
// one inode, one group and at most one group index. Until the root is durable, keep all old blocks.
struct transaction { unsigned used, added[18], retired[18]; };

static int stage(struct transaction *tx, struct ref *r, const void *data)
{
    if (!vol->available || tx->used == 18) return FULL;
    while (!mark(vol->cursor,1)) {
        unsigned i = vol->cursor/MAP_BITS;
        if (i < MAPS ? !vol->map[i] :
            (!vol->extended || !vol->extended[i-MAPS])) return FULL;
        if (++vol->cursor == vol->root.sectors) vol->cursor = 2;
    }
    tx->added[tx->used] = vol->cursor;
    tx->retired[tx->used++] = r->block;
    r->block = vol->cursor;
    r->crc = crc32(data,SECTOR);
    // A failed device write can also modify part of a recycled sector.
    for (unsigned i = 0; i < vol->stats.pages*PER_PAGE; ++i)
        if (vol->tags[i].block == vol->cursor) vol->tags[i].block = 0;
    return write_sector(vol->cursor,data) ? 0 : IO_ERROR;
}

static int cancel(struct transaction *tx, int error)
{
    while (tx->used) mark(tx->added[--tx->used],0);
    return error;
}

static void retire(struct transaction *tx)
{
    while (tx->used) {
        unsigned b = tx->retired[--tx->used];
        if (b) mark(b,0);
    }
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
    struct group *current = group(i);
    if (!current) return cancel(tx,IO_ERROR);
    struct group next;
    memcpy(&next,current,SECTOR);
    next.item[(n-1)%SLOTS] = value;
    struct root header;
    memcpy(&header,&vol->root,SECTOR);
    // The first 1024 nodes keep the one-level fast path.
    struct index index = {0};
    unsigned k = i < DIRECT ? i : DIRECT+(i-DIRECT)/FAN;
    struct ref *top = &header.group[k], *leaf = top;
    if (i >= DIRECT) {
        if (top->block && !load(*top,&index)) return cancel(tx,IO_ERROR);
        leaf = &index.child[(i-DIRECT)%FAN];
    }
    unsigned live = 0, empty = 0, retired_index = 0;
    for (unsigned j = 0; j < SLOTS; ++j) live += !!next.item[j].type;
    int rc = 0;
    if (live) rc = stage(tx,leaf,&next);
    else {
        empty = leaf->block;
        *leaf = (struct ref){0};
    }
    if (!rc && i >= DIRECT) {
        unsigned children = 0;
        for (unsigned j = 0; j < FAN; ++j) children += !!index.child[j].block;
        if (children) rc = stage(tx,top,&index);
        else {
            retired_index = top->block;
            *top = (struct ref){0};
        }
    }
    // Leave room for an unlink, including a possible second level.
    unsigned reserve = vol->high > DIRECT*SLOTS || i >= DIRECT ? 2 : 1;
    if (!rc && value.type && vol->available + !!vol->root.group[k].block < reserve)
        return cancel(tx,FULL);
    if (rc < 0 || !vol->disk->flush()) return cancel(tx,rc < 0 ? rc : IO_ERROR);
    ++header.generation;
    header.crc = checksum(&header);
    if (!write_sector(vol->bank^1,&header) || !vol->disk->flush()) {
        // The commit may have reached disk. Quarantine both versions until reboot.
        vol->readonly = 1;
        return IO_ERROR;
    }
    vol->bank ^= 1;
    struct slot *entry = &current->item[(n-1)%SLOTS];
    int existed = entry->type;
    int moved = existed && value.type &&
        (entry->parent != value.parent || entry->hash != value.hash);
    if (!value.type || moved) removed(n);
    memcpy(&vol->root,&header,SECTOR);
    *entry = value;
    if (!existed || moved) added(n,LIMIT);
    if (retired_index) mark(retired_index,0);
    if (empty) {
        while (vol->high && !kind(vol->high)) --vol->high;
        mark(empty,0);
        trim_cache(i);
    }
    retire(tx);
    return 0;
}

static int read_file(unsigned n, unsigned off, void *dst, unsigned len)
{
    struct inode node;
    int rc = load_inode(n,&node,0);
    if (rc < 0) return rc;
    if (!len || off >= node.size) return 0;
    if (len > node.size-off) len = node.size-off;
    unsigned width = span(node.size);
    if (!width) {
        memcpy(dst,node.bytes+off,len);
        return len;
    }
    unsigned done = 0;
    while (done < len) {
        unsigned pos = off%SECTOR;
        struct ref r = node.data[off/width];
        struct index page;
        for (unsigned w = width; w > SECTOR; w /= FAN) {
            if (!load(r,&page)) return IO_ERROR;
            r = page.child[off/(w/FAN)%FAN];
        }
        unsigned char buf[SECTOR];
        if (!load(r,buf)) return IO_ERROR;
        unsigned part = SECTOR-pos;
        if (part > len-done) part = len-done;
        memcpy((char *)dst+done,buf+pos,part);
        done += part;
        off += part;
    }
    return done;
}

static int edit(struct transaction *tx, struct ref *r, unsigned span,
                unsigned off, const unsigned char *src, unsigned len, const void *seed)
{
    struct index page;
    if (seed) {
        memset(&page,0,SECTOR);
        memcpy(&page,seed,INLINE_BYTES);
    } else if (!r->block) memset(&page,0,SECTOR);
    else if (!load(*r,&page)) return IO_ERROR;
    unsigned before = tx->used;
    if (span == SECTOR) {
        unsigned char *dst = (unsigned char *)&page+off;
        if (r->block && !seed) {
            unsigned i = 0;
            while (i < len && dst[i] == src[i]) ++i;
            if (i == len) return 0;
        }
        memcpy(dst,src,len);
    } else {
        unsigned width = span/FAN;
        while (len) {
            unsigned part = width-off%width;
            if (part > len) part = len;
            int rc = edit(tx,&page.child[off/width],width,off%width,src,part,0);
            if (rc < 0) return rc;
            off += part;
            src += part;
            len -= part;
        }
        // Keep the existing index if every child reference stayed intact.
        if (!seed && r->block && tx->used == before) return 0;
    }
    return stage(tx,r,&page);
}

// On growth, the old inline bytes or references form the prefix of the
// first new sector. A write is <= 4 KiB, so it crosses at most one threshold.
static int change(struct transaction *tx, struct inode *node, unsigned off,
                  const unsigned char *data, unsigned len)
{
    if (off > node->size) return BAD_PATH;
    if (len > PAGE_SIZE || len > max_bytes()-off) return FULL;
    unsigned previous = span(node->size);
    if (off+len > node->size) node->size = off+len;
    unsigned width = span(node->size);
    if (!width) {
        if (len) memcpy(node->bytes+off,data,len);
        return 0;
    }
    unsigned char prefix[INLINE_BYTES];
    if (previous != width) {
        memcpy(prefix,node->bytes,sizeof prefix);
        memset(node->data,0,sizeof node->data);
    }
    while (len) {
        unsigned part = width-off%width;
        if (part > len) part = len;
        int rc = edit(tx,&node->data[off/width],width,off%width,data,part,
                      previous == width ? 0 : prefix);
        if (rc < 0) return rc;
        previous = width;
        data += part;
        off += part;
        len -= part;
    }
    return 0;
}

// A long name lives in a separate checksummed sector. Short names retain
// the same 248-byte inline capacity as v3, even with owner and timestamps.
static int stage_name(struct transaction *tx, struct inode *node, const char *label)
{
    unsigned len = 0;
    while (label[len] && len < 256) ++len;
    if (!len || len >= 256) return BAD_PATH;
    memset(node->name,0,sizeof node->name);
    if (len < sizeof node->name) {
        memcpy(node->name,label,len);
        node->long_name = (struct ref){0};
        return 0;
    }
    char sector[SECTOR] = {0};
    memcpy(sector,label,len);
    return stage(tx,&node->long_name,sector);
}

static int update(unsigned n, struct slot s, struct inode *node, unsigned off,
                  const void *data, unsigned len, const char *label)
{
    struct transaction tx;
    tx.used = 0;
    unsigned old_name = node->long_name.block;
    int rc = label ? stage_name(&tx,node,label) : 0;
    if (!rc) rc = change(&tx,node,off,data,len);
    if (!rc) rc = stage(&tx,&s.inode,node);
    if (rc < 0) return cancel(&tx,rc);
    rc = publish(&tx,n,s);
    if (!rc && old_name && !node->long_name.block) mark(old_name,0);
    return rc;
}

static int write_file(unsigned n, unsigned off, const void *data, unsigned len, int truncate)
{
    if (vol->readonly) return READ_ONLY;
    struct inode node, old;
    struct slot s;
    int rc = load_inode(n,&node,&s);
    if (rc < 0) return rc;
    if (truncate) {
        memcpy(&old,&node,SECTOR);
        memset(node.data,0,sizeof node.data);
        node.size = 0;
    }
    node.attr.mtime = node.attr.ctime = wall_seconds();
    rc = update(n,s,&node,off,data,len,0);
    if (rc < 0) return rc;
    if (truncate && !tree(&old,0)) vol->readonly = 1;
    return len;
}

static int setattr(unsigned n, const struct attributes *attr)
{
    if (vol->readonly) return READ_ONLY;
    if (!n || attr->mode > 0777) return BAD_PATH;
    struct inode node;
    struct slot s;
    int rc = load_inode(n,&node,&s);
    if (rc < 0) return rc;
    node.attr.owner = attr->owner;
    node.attr.mode = attr->mode;
    node.attr.ctime = wall_seconds();
    return update(n,s,&node,0,0,0,0);
}

static int rename_node(unsigned n, unsigned dir, const char *label)
{
    if (vol->readonly) return READ_ONLY;
    if (!n || n > LIMIT || dir > LIMIT || kind(dir) != DIR_NODE) return BAD_PATH;
    for (unsigned p = dir; p; p = parent(p)) if (p == n) return BAD_PATH;
    int other = lookup(dir,label);
    if (other != NOT_FOUND) return other == (int)n ? 0 : other < 0 ? other : EXISTS;
    struct inode node;
    struct slot s;
    int rc = load_inode(n,&node,&s);
    if (rc < 0) return rc;
    s.parent = dir;
    s.hash = hash(label);
    node.attr.ctime = wall_seconds();
    return update(n,s,&node,0,0,0,label);
}

static int insert(unsigned dir, const char *label, unsigned type, struct inode *node,
                  const void *data, unsigned len, struct identity owner)
{
    if (vol->readonly) return READ_ONLY;
    unsigned n = 1;
    while (n <= LIMIT && kind(n)) ++n;
    if (n > LIMIT || !prepare((n-1)/SLOTS)) return FULL;
    struct slot s = {dir,type,hash(label),{0,0}};
    node->attr.owner = owner;
    node->attr.mode = type == DIR_NODE ? 0755 : type == LINK_NODE ? 0777 : 0644;
    node->attr.mtime = node->attr.ctime = wall_seconds();
    int rc = update(n,s,node,0,data,len,label);
    if (rc < 0) trim_cache((n-1)/SLOTS);
    return rc < 0 ? rc : (int)n;
}

static int create(unsigned dir, const char *label, unsigned type, const void *data,
                  unsigned len, struct identity owner)
{
    struct inode node = {0};
    return insert(dir,label,type,&node,data,len,owner);
}

// Only the descriptor owns this tree. Its sectors are reserved in the live
// bitmap, but no root can reach them until a single successful publication.
struct pending {
    struct inode node;
    unsigned dir;
    int error;
    struct identity owner;
    char label[256];
};
_Static_assert(sizeof(struct pending) <= PAGE_SIZE, "pending inode");

static int begin(struct pending **out, unsigned dir, const char *name, struct identity owner)
{
    if (vol->readonly) return READ_ONLY;
    if (vol->count == LIMIT) return FULL;
    struct pending *p = page_alloc();
    if (!p) return FULL;
    // page_alloc returns zeroed storage.
    for (unsigned i = 0; name[i]; ++i) p->label[i] = name[i];
    p->owner = owner;
    p->dir = dir;
    p->error = 0;
    *out = p;
    return 0;
}

static int append(struct pending *p, const void *src, unsigned len)
{
    if (vol->readonly) return READ_ONLY;
    if (p->error) return p->error;
    struct inode next;
    memcpy(&next,&p->node,SECTOR);
    struct transaction tx;
    tx.used = 0;
    int rc = change(&tx,&next,next.size,src,len);
    if (rc < 0) {
        p->error = cancel(&tx,rc);
        return rc;
    }
    memcpy(&p->node,&next,SECTOR);
    retire(&tx);
    return len;
}

static int finish(struct pending *p, int commit)
{
    int rc = commit ? p->error : 0;
    if (commit && !rc) {
        int n = lookup(p->dir,p->label);
        if (n == NOT_FOUND) {
            rc = insert(p->dir,p->label,FILE_NODE,&p->node,0,0,p->owner);
            if (rc > 0) rc = 0;
        } else rc = n < 0 ? n : EXISTS;
    }
    // A failed root write or final flush is ambiguous. Keep the disk
    // read-only and let remount decide which sectors are safe to reuse.
    if ((!commit || rc) && !vol->readonly && !tree(&p->node,0)) {
        vol->readonly = 1;
        rc = IO_ERROR;
    }
    page_free(p);
    return rc;
}

static int remove_node(unsigned n)
{
    if (vol->readonly) return READ_ONLY;
    for (unsigned i = 1; i <= vol->high; ++i)
        if (kind(i) && parent(i) == n) return BUSY;
    struct inode old;
    struct slot s;
    int rc = load_inode(n,&old,&s);
    if (rc < 0) return rc;
    struct transaction tx;
    tx.used = 0;
    rc = publish(&tx,n,(struct slot){0});
    if (rc < 0) return rc;
    mark(s.inode.block,0);
    if (old.long_name.block) mark(old.long_name.block,0);
    if (!tree(&old,0)) vol->readonly = 1;
    if (!vol->count) release_buffers();
    return 0;
}

static void info(struct fs_info *s)
{
    *s = (struct fs_info){vol->root.sectors,vol->available,vol->count,LIMIT,
                          vol->root.generation,vol->readonly,vol->root.magic == V6 ? 6 : 5};
}

static const struct fs_ops ops = {
    .info=info, .lookup=lookup, .create=create, .remove=remove_node,
    .begin=begin, .append=append, .finish=finish, .kind=kind,
    .stat=stat_node, .setattr=setattr, .rename_node=rename_node,
    .parent=parent, .name=name, .list=list, .read=read_file, .write=write_file
};

static const struct fs_ops *mount_range(const struct block *dev, unsigned long start,
                                        unsigned long length)
{
    vantfs_cache_clear(0);
    reset();
    vol->disk = dev;
    vol->start = start;
    vol->length = length;
    if (length < 8 || length > MAP_BITS*V6_MAPS) return 0;
    struct root h[2];
    int ok[2];
    for (unsigned i = 0; i < 2; ++i) {
        if (!read_sector(i,&h[i])) return 0;
        ok[i] = (h[i].magic == V6 || (h[i].magic == V5 && length <= MAP_BITS*MAPS)) &&
                h[i].sectors == length &&
                h[i].crc == checksum(&h[i]) && !(h[i].reserved[0] | h[i].reserved[1] |
                h[i].reserved[2] | h[i].reserved[3]);
    }
    if (ok[0] && ok[1] && h[0].magic != h[1].magic) return 0;
    vol->bank = ok[1] && (!ok[0] || (int)(h[1].generation-h[0].generation) > 0);
    vol->device_error = 0;
    vol->readonly = !ok[vol->bank^1];
    for (unsigned i = 0; i < 2 && ok[vol->bank]; ++i) {
        memcpy(&vol->root,&h[vol->bank],SECTOR);
        if (validate()) {
            vantfs_cache_clear(1);
            return &ops;
        }
        reset();
        if (vol->device_error) break;
        vol->bank ^= 1;
        vol->readonly = 1;
    }
    return 0;
}

void vantfs_unmount_all(void)
{
    for (unsigned i = 0; i < MAX_VOLUMES; ++i) {
        if (!volumes[i]) continue;
        vantfs_select(i);
        vantfs_cache_clear(0);
        reset();
        if (i) {
            page_free(volumes[i]);
            volumes[i] = 0;
        }
    }
    vol = &primary;
}

const struct fs_ops *vantfs_attach(unsigned index, const struct block *dev,
                                   unsigned long start, unsigned long length)
{
    if (index >= MAX_VOLUMES || start >= dev->sectors || length > dev->sectors-start)
        return 0;
    if (index && (volumes[index] || !(volumes[index] = page_alloc()))) return 0;
    vantfs_select(index);
    const struct fs_ops *result = mount_range(dev,start,length);
    if (!result && index) {
        page_free(volumes[index]);
        volumes[index] = 0;
        vol = &primary;
    }
    return result;
}

const struct fs_ops *vantfs_mount(const struct block *dev)
{
    vantfs_unmount_all();
    return vantfs_attach(0,dev,0,dev->sectors);
}
