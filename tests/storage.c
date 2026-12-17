// Host-side tests link the actual filesystem, replacing only the block device.
#include "vfs.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include "memory.h"
#include "kstring.h"

enum { BLOCKS = 8192, BYTES = SECTOR*BLOCKS };
static unsigned char media[BYTES], snapshot[BYTES], model[BYTES], result[BYTES];
static int step, fail, torn, pages;
static const struct fs_ops *fs;

// vfs_pwd is the only VFS routine using the console.
static char output[6000];
static unsigned used;
void print(const char *s)
{
    size_t len = strlen(s);
    assert(used+len < sizeof output);
    memcpy(output+used,s,len+1);
    used += len;
}

extern unsigned vantfs_parent_steps;
static int allowance = -1;
static unsigned char held[BLOCKS/8];
static int capture;

int vantfs_test_retained(unsigned b)
{
    return b < BLOCKS && (held[b/8] & (1u << (b%8)));
}

void *page_alloc(void)
{
    if (!allowance) return NULL;
    if (allowance > 0) --allowance;
    void *p = calloc(1,PAGE_SIZE);
    assert(p);
    ++pages;
    return p;
}

int page_free(void *p)
{
    --pages;
    free(p);
    return 1;
}

static unsigned reads, corrupt_read;
static unsigned long spare = 256;
unsigned long free_pages(void) { return spare; }

static int read_block(unsigned long b, void *p)
{
    assert(b < BLOCKS);
    ++reads;
    if (capture && b >= 2) held[b/8] |= 1u << (b%8);
    memcpy(p,media+b*SECTOR,SECTOR);
    if (corrupt_read) ((unsigned char *)p)[0] ^= 1;
    return 1;
}

// Record a successful transaction independently of the I/O error injector.
// BLOCKS is outside the disk and marks a completed flush.
struct event { unsigned long block; unsigned char data[SECTOR]; };
static struct event log_entries[32];
static unsigned recording, recorded;

static void record(unsigned long block, const void *data)
{
    if (!recording) return;
    assert(recorded < sizeof log_entries/sizeof log_entries[0]);
    struct event *e = &log_entries[recorded++];
    e->block = block;
    if (data) memcpy(e->data,data,SECTOR);
}

static int write_block(unsigned long b, const void *p)
{
    assert(b < BLOCKS && !vantfs_test_retained(b));
    if (++step == fail) {
        memcpy(media+b*SECTOR,p,torn);
        return 0;
    }
    record(b,p);
    memcpy(media+b*SECTOR,p,SECTOR);
    return 1;
}

static int flush(void)
{
    if (++step == fail) return 0;
    record(BLOCKS,NULL);
    return 1;
}
static struct block dev = {BLOCKS,read_block,write_block,flush};

static void mount_disk(void)
{
    fs = vantfs_mount(&dev);
    assert(fs && vfs_mount(fs));
    step = fail = 0;
}

static unsigned long long clock_value = 1700000000ULL;
unsigned long long wall_seconds(void) { return clock_value; }

static int file_size(unsigned n)
{
    struct file_stat st;
    assert(!fs->stat(n,&st));
    return st.size;
}

static void verify(unsigned n, const void *data, unsigned len)
{
    assert(file_size(n) == (int)len);
    assert(fs->read(n,0,result,len+1) == (int)len);
    assert(!memcmp(result,data,len));
}

static void cache_checks(void)
{
    memcpy(snapshot,media,BYTES);
    memset(model,0xa5,PAGE_SIZE);
    int n = fs->create(0,"sample",FILE_NODE,model,PAGE_SIZE,(struct identity){0});
    assert(n == 1);
    mount_disk();
    assert(!vantfs_cache_stats().pages && !vantfs_cache_stats().misses);
    corrupt_read = 1;
    assert(fs->read(n,0,result,1) == IO_ERROR);
    assert(!vantfs_cache_stats().pages);
    corrupt_read = 0;
    spare = 16;
    verify(n,model,PAGE_SIZE);
    assert(!vantfs_cache_stats().pages);
    spare = 256;
    reads = 0;
    verify(n,model,PAGE_SIZE);
    assert(reads == 9 && vantfs_cache_stats().pages == 2);
    verify(n,model,PAGE_SIZE);
    assert(reads == 9 && vantfs_cache_stats().hits);
    for (unsigned i = 1; i < 6; ++i) {
        memset(model+i*PAGE_SIZE,i,PAGE_SIZE);
        assert(fs->write(n,i*PAGE_SIZE,model+i*PAGE_SIZE,PAGE_SIZE,0) == PAGE_SIZE);
    }
    verify(n,model,6*PAGE_SIZE);
    assert(vantfs_cache_stats().pages == 4 && vantfs_cache_stats().evictions);
    vantfs_cache_clear(0);
    assert(pages == 2);
    verify(n,model,6*PAGE_SIZE);
    assert(!vantfs_cache_stats().hits && !vantfs_cache_stats().pages);
    memcpy(media,snapshot,BYTES);
    mount_disk();
    assert(!pages && vantfs_cache_stats().enabled);
    memset(model,0,6*PAGE_SIZE);
    puts("cache hits, pressure, eviction, bypass and remount passed");
}

static void repeated_writes(void)
{
    assert(!pages);
    memset(model,123,5*PAGE_SIZE);
    int n = fs->create(0,"repeat",FILE_NODE,model,PAGE_SIZE,(struct identity){0});
    assert(n == 1);
    for (unsigned size = PAGE_SIZE; size <= 5*PAGE_SIZE; size += PAGE_SIZE) {
        if (size > PAGE_SIZE)
            assert(fs->write(n,size-PAGE_SIZE,model+size-PAGE_SIZE,PAGE_SIZE,0) == PAGE_SIZE);
        if (size != PAGE_SIZE && size != 5*PAGE_SIZE) continue;
        unsigned off = size-PAGE_SIZE;
        step = 0;
        assert(fs->write(n,off,model+off,PAGE_SIZE,0) == PAGE_SIZE);
        assert(step == 5); // inode, group, root and two flushes
        model[off+1]++;
        step = 0;
        assert(fs->write(n,off,model+off,PAGE_SIZE,0) == PAGE_SIZE);
        assert(step == (size == PAGE_SIZE ? 6 : 7));
        mount_disk();
        verify(n,model,size);
    }
    assert(!fs->remove(n));
    mount_disk();
    puts("unchanged data and index sectors reused");
}

static void failures(void)
{
    unsigned char buf[4096];
    memset(buf,0x55,sizeof buf);
    int n = fs->create(0,"item",FILE_NODE,"before",6,(struct identity){0});
    assert(n == 1);
    memcpy(snapshot,media,BYTES);
    step = 0;
    assert(fs->write(n,0,buf,sizeof buf,1) == sizeof buf);
    int events = step;
    assert(events == 13); // 8 data, inode, group, flush, root, flush
    int cuts[] = {0, 7, 173, 511, 512};
    for (int i = 1; i <= events; ++i) {
        for (unsigned j = 0; j < sizeof cuts/sizeof cuts[0]; ++j) {
            memcpy(media,snapshot,BYTES);
            mount_disk();
            fail = i;
            torn = cuts[j];
            assert(fs->write(n,0,buf,sizeof buf,1) == IO_ERROR);
            verify(n,"before",6);
            mount_disk();
            assert(fs->lookup(0,"item") == n);
            if (file_size(n) == 6) verify(n,"before",6);
            else verify(n,buf,sizeof buf);
        }
    }
    memcpy(media,snapshot,BYTES);
    mount_disk();
    assert(fs->remove(n) == 0);
    printf("%d fault injections passed\n", events*5);
}

enum { DROP, KEEP, ALTERNATE, TORN, POLICIES };

// Stop after each I/O. Only writes covered by the last flush are guaranteed
// durable. Later sectors can be absent, reordered or partially written.
static void replay(unsigned end, unsigned policy)
{
    unsigned durable = 0;
    for (unsigned i = 0; i < end; ++i)
        if (log_entries[i].block == BLOCKS) durable = i+1;
    memcpy(media,snapshot,BYTES);
    for (unsigned i = 0; i < end; ++i) {
        const struct event *e = &log_entries[i];
        if (e->block == BLOCKS) continue;
        unsigned len = SECTOR;
        if (i >= durable) {
            if (policy == DROP || (policy == ALTERNATE && (i-durable)%2 == 0)) continue;
            if (policy == TORN && i == end-1) len = 7;
        }
        memcpy(media+e->block*SECTOR,e->data,len);
    }
}

static void power_loss(void)
{
    // One append promotes a direct file to an indexed file. A torn new root
    // must not expose the new index, a partial suffix or an unrelated change.
    enum { PREFIX = 31*SECTOR, TOTAL = PREFIX+PAGE_SIZE };
    for (unsigned i = 0; i < TOTAL; ++i) model[i] = (i*37+i/97)%251;
    assert(vfs_store("other","keep",4,0) == 4);
    int n = fs->create(0,"item",FILE_NODE,NULL,0,(struct identity){0});
    assert(n == 2);
    for (unsigned i = 0; i < PREFIX; i += PAGE_SIZE) {
        unsigned len = PREFIX-i > PAGE_SIZE ? PAGE_SIZE : PREFIX-i;
        assert(fs->write(n,i,model+i,len,0) == (int)len);
    }
    struct fs_info before, after, actual;
    fs->info(&before);
    memcpy(snapshot,media,BYTES);
    recorded = 0;
    recording = 1;
    assert(fs->write(n,PREFIX,model+PREFIX,PAGE_SIZE,0) == PAGE_SIZE);
    recording = 0;
    fs->info(&after);
    assert(after.generation == before.generation+1);
    assert(recorded >= 4 && log_entries[recorded-3].block == BLOCKS);
    assert(log_entries[recorded-2].block < 2 && log_entries[recorded-1].block == BLOCKS);
    for (unsigned i = 0; i < recorded-3; ++i)
        assert(log_entries[i].block >= 2 && log_entries[i].block < BLOCKS);

    for (unsigned end = 1; end <= recorded; ++end) {
        for (unsigned policy = 0; policy < POLICIES; ++policy) {
            replay(end,policy);
            mount_disk();
            fs->info(&actual);
            int pending_root = end == recorded-1;
            int committed = end == recorded || (pending_root && policy == KEEP);
            struct fs_info expected = committed ? after : before;
            assert(actual.generation == expected.generation && actual.nodes == expected.nodes);
            assert(actual.available == expected.available);
            assert(actual.degraded == (pending_root && policy == TORN));
            assert(fs->lookup(0,"item") == n && fs->lookup(0,"other") == 1);
            verify(1,"keep",4);
            verify(n,model,committed ? TOTAL : PREFIX);
            if (actual.degraded) assert(fs->remove(n) == READ_ONLY);
        }
    }
    assert(!fs->remove(n) && !fs->remove(1));
    printf("%u power loss cases passed (%u writes and flushes, %u policies)\n",
           recorded*POLICIES,recorded,POLICIES);
}

static void layouts(void)
{
    // At each promotion, keep the old prefix and trim all blocks on truncate.
    const unsigned limits[] = {248,31*SECTOR,31*64*SECTOR};
    for (unsigned i = 0; i < sizeof limits/sizeof limits[0]; ++i) {
        unsigned end = limits[i];
        for (unsigned j = 0; j < end+PAGE_SIZE; ++j) model[j] = (j*23+17)%251;
        int n = fs->create(0,"prefix",FILE_NODE,NULL,0,(struct identity){0});
        assert(n == 1);
        for (unsigned j = 0; j < end; j += PAGE_SIZE) {
            unsigned len = end-j > PAGE_SIZE ? PAGE_SIZE : end-j;
            assert(fs->write(n,j,model+j,len,0) == (int)len);
        }
        mount_disk();
        verify(n,model,end);
        memcpy(snapshot,media,BYTES);
        for (int j = 0; j < 2; ++j) {
            unsigned off = j ? end-1 : end;
            unsigned len = j ? PAGE_SIZE : 1;
            memcpy(media,snapshot,BYTES);
            mount_disk();
            if (j) model[off] ^= 0xff;
            assert(fs->write(n,off,model+off,len,0) == (int)len);
            mount_disk();
            verify(n,model,off+len);
            assert(fs->write(n,0,"tiny",4,1) == 4);
            mount_disk();
            verify(n,"tiny",4);
            struct fs_info s;
            fs->info(&s);
            assert(s.available == BLOCKS-4);
            assert(!fs->remove(n));
            assert(pages == 1);
        }
    }
    puts("all three storage transitions and truncation passed");
}

enum { STAGED = OPEN_CREATE | OPEN_WRITE | OPEN_EXCL | OPEN_STAGED };

static int copy_data(unsigned length)
{
    struct files files;
    vfs_init_files(&files);
    int fd = vfs_open(&files,"dst",STAGED);
    assert(fd >= 3);
    for (unsigned off = 0; off < length; off += 1024) {
        unsigned len = length-off > 1024 ? 1024 : length-off;
        int rc = vfs_write(&files,fd,model+off,len);
        assert(fs->lookup(0,"dst") == NOT_FOUND);
        if (rc < 0) {
            // Even a mistaken commit after a failed write cannot publish a prefix.
            assert(vfs_commit(&files,fd) == rc);
            vfs_close_all(&files);
            return rc;
        }
        assert(rc == (int)len);
    }
    int rc = vfs_commit(&files,fd);
    vfs_close_all(&files);
    return rc;
}

static void staged_copy(void)
{
    unsigned len = 17*1024+53;
    int n = fs->create(0,"src",FILE_NODE,"source",6,(struct identity){0});
    assert(n == 1);
    struct fs_info before, after;
    fs->info(&before);
    struct files files;
    vfs_init_files(&files);
    int fd = vfs_open(&files,"dst",STAGED);
    assert(fd >= 3 && vfs_read(&files,fd,result,1) == BAD_FD);
    assert(vfs_write(&files,fd,model,1024) == 1024);
    vfs_close_all(&files);
    fs->info(&after);
    assert(before.available == after.available && pages == 2 + (int)vantfs_cache_stats().pages);
    assert(fs->lookup(0,"dst") == NOT_FOUND);

    vfs_init_files(&files);
    // Competing exclusive creations must never overwrite a committed file.
    fd = vfs_open(&files,"dst",STAGED);
    int other = vfs_open(&files,"dst",STAGED);
    assert(fd >= 3 && other >= 3);
    assert(vfs_write(&files,other,model,1024) == 1024);
    assert(vfs_commit(&files,fd) == 0 && vfs_commit(&files,other) == EXISTS);
    vfs_close_all(&files);
    assert(file_size(2) == 0 && !fs->remove(2));
    fs->info(&before);
    memcpy(snapshot,media,BYTES);
    step = 0;
    assert(!copy_data(len));
    int events = step;
    fs->info(&after);
    assert(after.generation == before.generation+1);
    assert(events > 30);
    verify(2,model,len);
    const int cuts[] = {0, 7, 173, 511, 512};
    for (int i = 1; i <= events; ++i) {
        for (unsigned j = 0; j < sizeof cuts/sizeof cuts[0]; ++j) {
            memcpy(media,snapshot,BYTES);
            mount_disk();
            fail = i;
            torn = cuts[j];
            assert(copy_data(len) == IO_ERROR);
            fs->info(&after);
            assert(pages == 2 + (int)vantfs_cache_stats().pages && fs->lookup(0,"dst") == NOT_FOUND);
            assert(after.degraded || after.available == before.available);
            mount_disk();
            verify(n,"source",6);
            int id = fs->lookup(0,"dst");
            if (id > 0) verify(id,model,len);
            else assert(id == NOT_FOUND);
        }
    }
    memcpy(media,snapshot,BYTES);
    mount_disk();
    assert(!fs->remove(n));
    printf("%d interrupted staged copies passed\n", events*5);
}

static void density(void)
{
    struct fs_info s;
    char name[16];
    for (int i = 0; i < 4096; ++i) {
        snprintf(name,sizeof name,"item%d",i);
        assert(fs->create(0,name,FILE_NODE,"hello\n",6,(struct identity){0}) == i+1);
    }

    assert(!vfs_rename("item33","moved"));
    assert(fs->lookup(0,"item33") == NOT_FOUND && fs->lookup(0,"moved") == 34);
    assert(!vfs_rename("moved","item33"));
    fs->info(&s);
    assert(s.available == BLOCKS-2-128-4096-2 && pages == 20 + (int)vantfs_cache_stats().pages);
    mount_disk();
    for (int i = 4095; i >= 0; --i) {
        snprintf(name,sizeof name,"item%d",i);
        assert(fs->lookup(0,name) == i+1);
        verify(i+1,"hello\n",6);
        assert(!fs->remove(i+1));
        assert(fs->lookup(0,name) == NOT_FOUND);
    }
    fs->info(&s);
    assert(!s.nodes && s.available == BLOCKS-2 && pages == 1);
    puts("4096 small files: 4226 sectors plus two roots, cache released");
}

static void boundaries(void)
{
    unsigned len = 2*1024*1024 + 4096;
    unsigned n = fs->create(0,"large",FILE_NODE,NULL,0,(struct identity){0});
    assert(n == 1);
    for (unsigned i = 0; i < len; ++i) model[i] = (i*37+i/97)%251;
    for (unsigned i = 0; i < len; i += PAGE_SIZE)
        assert(fs->write(n,i,model+i,PAGE_SIZE,0) == PAGE_SIZE);
    unsigned offsets[] = {1,511,32767,2*1024*1024-1};
    for (unsigned j = 0; j < sizeof offsets/sizeof offsets[0]; ++j) {
        unsigned off = offsets[j];
        memset(model+off,0xef-j,PAGE_SIZE);
        step = 0;
        assert(fs->write(n,off,model+off,PAGE_SIZE,0) == PAGE_SIZE);
        assert(step <= 18);
    }
    mount_disk();
    verify(n,model,len);
    assert(fs->write(n,0,"new",3,1) == 3);
    mount_disk();
    verify(n,"new",3);
    assert(fs->remove(n) == 0);
    printf("unaligned writes across 512 B, 32 KiB and 2 MiB passed\n");
}

static unsigned seed;

static unsigned sample(unsigned bound)
{
    seed = seed*1664525u+1013904223u;
    return (seed >> 8) % bound;
}

static void workload(unsigned initial, int cache)
{
    // Use the same sequence with and without caching. Check the entire
    // namespace against the byte model after each simulated restart.
    enum { FILES = 20, CAP = 64*1024, OPERATIONS = 10000 };
    unsigned ids[FILES] = {0}, sizes[FILES] = {0};
    seed = initial;
    vantfs_cache_clear(cache);
    for (unsigned i = 1; i <= OPERATIONS; ++i) {
        unsigned k = sample(FILES);
        unsigned char *expected = model+k*CAP;
        char name[16];
        snprintf(name,sizeof name,"data%u",k);
        if (ids[k] && !sample(11)) {
            assert(!fs->remove(ids[k]));
            ids[k] = 0;
            assert(fs->lookup(0,name) == NOT_FOUND);
        } else {
            if (!ids[k]) {
                int n = fs->create(0,name,FILE_NODE,NULL,0,(struct identity){0});
                assert(n > 0);
                ids[k] = n;
                sizes[k] = 0;
            }
            unsigned truncate = !sample(13) || sizes[k] > CAP-PAGE_SIZE;
            unsigned off = truncate ? 0 : (sample(2) ? sizes[k] : sample(sizes[k]+1));
            unsigned len = sample(PAGE_SIZE)+1;
            for (unsigned j = 0; j < len; ++j) expected[off+j] = sample(256);
            assert(fs->write(ids[k],off,expected+off,len,truncate) == (int)len);
            if (truncate || off+len > sizes[k]) sizes[k] = off+len;
            assert(fs->lookup(0,name) == (int)ids[k]);
            verify(ids[k],expected,sizes[k]);
        }
        if (i%47 && i != OPERATIONS) continue;
        struct fs_info before, after;
        fs->info(&before);
        mount_disk();
        vantfs_cache_clear(cache);
        fs->info(&after);
        assert(before.available == after.available && before.generation == after.generation);
        unsigned live = 0;
        for (unsigned j = 0; j < FILES; ++j) {
            snprintf(name,sizeof name,"data%u",j);
            int id = fs->lookup(0,name);
            if (!ids[j]) assert(id == NOT_FOUND);
            else {
                assert(id == (int)ids[j]);
                verify(ids[j],model+j*CAP,sizes[j]);
                ++live;
            }
        }
        assert(!after.degraded && after.nodes == live && before.nodes == live);
        if (!cache) assert(!vantfs_cache_stats().pages);
    }
    for (unsigned k = 0; k < FILES; ++k)
        if (ids[k]) assert(!fs->remove(ids[k]));
    mount_disk();
    struct fs_info s;
    fs->info(&s);
    assert(!s.nodes && s.available == BLOCKS-2 && !pages);
    printf("%d mixed operations passed (seed %#x, cache %s), all blocks reclaimed\n",
           OPERATIONS,initial,cache ? "on" : "off");
}

static void permissions(void)
{
    struct identity admin = {0}, alice = {42,7}, bob = {43,7}, eve = {44,8};
    struct file_stat st;
    struct files files;
    assert(!vfs_mkdir("home"));
    assert(!vfs_chown("home",alice));
    vfs_set_actor(alice);
    assert(vfs_store("home/n","hello",5,0) == 5);
    assert(!vfs_stat("home/n",&st) && st.attr.owner.uid == 42 && st.attr.owner.gid == 7);
    assert(st.attr.mode == 0644 && st.attr.mtime == clock_value);
    ++clock_value;
    assert(!vfs_chmod("home/n",0640));
    assert(!vfs_stat("home/n",&st) && st.attr.ctime == clock_value);
    assert(st.attr.mtime == clock_value-1);
    assert(!vfs_symlink("../home/n","home/ref"));
    assert(vfs_symlink("home","alias") == DENIED);
    vfs_set_actor(bob);
    assert(vfs_chown("home/n",bob) == DENIED && vfs_chmod("home/n",0777) == DENIED);
    assert(vfs_store("home/ref","x",1,1) == DENIED);
    assert(vfs_remove("home/ref",0) == DENIED);
    vfs_init_files(&files);
    vfs_set_actor(eve);
    int fd = vfs_open(&files,"home/ref",0);
    assert(fd >= 3 && vfs_read(&files,fd,result,5) == 5 && !memcmp(result,"hello",5));
    assert(!vfs_close(&files,fd));
    vfs_close_all(&files);
    vfs_init_files(&files);
    assert(vfs_open(&files,"home/ref",0) == DENIED);
    vfs_close_all(&files);
    vfs_set_actor(alice);
    assert(!vfs_chmod("home",0700));
    vfs_set_actor(bob);
    assert(vfs_stat("home/n",&st) == DENIED);
    assert(vfs_cd("home") == DENIED);
    vfs_set_actor(alice);
    assert(!vfs_chmod("home",0770));
    vfs_set_actor(bob);
    vfs_init_files(&files);
    fd = vfs_open(&files,"home/out",STAGED);
    assert(fd >= 3 && vfs_write(&files,fd,model,1024) == 1024);
    vfs_set_actor(alice);
    assert(!vfs_chmod("home",0700));
    assert(vfs_commit(&files,fd) == DENIED);
    vfs_close_all(&files);
    assert(vfs_stat("home/out",&st) == NOT_FOUND);
    assert(!vfs_rename("home/n","home/m"));
    assert(vfs_store("home/m","!",1,1) == 1);
    assert(!vfs_stat("home/m",&st) && st.attr.mtime == clock_value);
    vfs_set_actor(admin);
    mount_disk();
    assert(!vfs_stat("home/m",&st) && st.attr.mode == 0640 && st.attr.owner.uid == 42);
    assert(!vfs_remove("home/ref",0) && !vfs_remove("home/m",0) && !vfs_remove("home",1));
    puts("owner, group, other, traversal, descriptor identity and timestamps passed");
}

static void rename_failures(void)
{
    assert(!vfs_mkdir("a") && !vfs_mkdir("b"));
    assert(vfs_store("a/file",model,1024,0) == 1024);
    assert(!vfs_chmod("a/file",0600));
    assert(!vfs_chown("a/file",(struct identity){99,66}));
    char path[258] = "b/";
    memset(path+2,'y',255);
    path[257] = 0;
    struct file_stat orig, after;
    assert(!vfs_stat("a/file",&orig));
    memcpy(snapshot,media,BYTES);
    step = 0;
    assert(!vfs_rename("a/file",path));
    int events = step;
    assert(events == 6);
    int cuts[] = {0, 7, 173, 511, 512};
    for (int i = 1; i <= events; ++i) {
        for (unsigned j = 0; j < sizeof cuts/sizeof cuts[0]; ++j) {
            memcpy(media,snapshot,BYTES);
            mount_disk();
            fail = i;
            torn = cuts[j];
            assert(vfs_rename("a/file",path) == IO_ERROR);
            mount_disk();
            int a = vfs_stat("a/file",&after), b = vfs_stat(path,&after);
            assert((a == 0 && b == NOT_FOUND) || (a == NOT_FOUND && b == 0));
            assert(orig.id == after.id && after.attr.mode == 0600);
            assert(after.attr.owner.uid == 99 && after.attr.owner.gid == 66);
            verify(after.id,model,1024);
        }
    }
    memcpy(media,snapshot,BYTES);
    mount_disk();
    assert(!vfs_rename("a/file",path));
    assert(!vfs_rename(path,"b/short"));
    assert(!vfs_remove("b/short",0) && !vfs_remove("a",1) && !vfs_remove("b",1));
    struct fs_info info;
    fs->info(&info);
    assert(info.available == BLOCKS-2);
    printf("%d interrupted renames passed\n",events*5);
}

static void links(void)
{
    assert(!vfs_mkdir("a") && !vfs_mkdir("a/b"));
    assert(vfs_rename("a","a/b/child") == BAD_PATH);
    assert(!vfs_symlink("a/b","b"));
    assert(!vfs_symlink("..","b/up"));
    assert(vfs_store("b/up/hello","hey",3,0) == 3);
    assert(!vfs_symlink("/a/hello","absolute"));
    assert(!vfs_symlink("gone","dangling"));
    assert(!vfs_symlink("loop","loop"));
    assert(!vfs_symlink("two","one") && !vfs_symlink("one","two"));
    struct files files;
    mount_disk();
    vfs_init_files(&files);
    int fd = vfs_open(&files,"absolute",0);
    assert(fd >= 3 && vfs_read(&files,fd,result,3) == 3 && !memcmp(result,"hey",3));
    assert(!vfs_close(&files,fd));
    assert(vfs_open(&files,"dangling",0) == NOT_FOUND);
    assert(vfs_open(&files,"dangling",STAGED) == EXISTS);
    assert(vfs_open(&files,"loop",0) == LINK_LOOP && vfs_open(&files,"two",0) == LINK_LOOP);
    vfs_close_all(&files);
    assert(vfs_rename("a/hello","absolute") == EXISTS);
    assert(!vfs_remove("one",0) && !vfs_remove("two",0) && !vfs_remove("loop",0));
    assert(!vfs_remove("dangling",0) && !vfs_remove("absolute",0));
    assert(!vfs_remove("b/up",0) && !vfs_remove("b",0));
    assert(!vfs_remove("a/b",1) && !vfs_remove("a/hello",0) && !vfs_remove("a",1));
    puts("relative, absolute, missing and cyclic links passed");
}

static void fragmentation(void)
{
    // Fill with small files. After removing alternate files there is enough
    // room in aggregate but no contiguous run for the replacement payload.
    unsigned n = 0;
    for (;;) {
        char name[16];
        snprintf(name,sizeof name,"f%u",n);
        int rc = fs->create(0,name,FILE_NODE,model,4096,(struct identity){0});
        if (rc == FULL) break;
        assert(rc == (int)++n);
    }
    assert(n > 600);
    for (unsigned i = 2; i <= n; i += 2) assert(!fs->remove(i));
    unsigned len = 1024*1024;
    for (unsigned i = 4096; i < len; i += PAGE_SIZE)
        assert(fs->write(1,i,model+i,PAGE_SIZE,0) == PAGE_SIZE);
    mount_disk();
    verify(1,model,len);
    for (unsigned i = 3; i <= n; i += 2) verify(i,model,4096);
    printf("fragmentation passed (%u files before unlink)\n",n);
}

enum { LARGE_SECTORS = 1 << 24, PREFIX_BYTES = 66 << 20 };
static unsigned char *prefix, last[SECTOR];

static unsigned char *sector_at(unsigned long b)
{
    if (b == LARGE_SECTORS-1) return last;
    assert(b < PREFIX_BYTES/SECTOR);
    return prefix+b*SECTOR;
}

static int large_read(unsigned long b, void *p)
{
    memcpy(p,sector_at(b),SECTOR);
    return 1;
}

static int maximum_read(unsigned long b, void *p)
{
    if (b < 65536) return large_read(b,p);
    assert(b < 65536+(1u << 21));
    memset(p,0,SECTOR);
    return 1;
}

static int large_write(unsigned long b, const void *p)
{
    memcpy(sector_at(b),p,SECTOR);
    return 1;
}

static void large_volume(const char *path)
{
    struct block disk = {LARGE_SECTORS,large_read,large_write,flush};
    FILE *f = fopen(path,"rb");
    prefix = calloc(1,PREFIX_BYTES);
    assert(prefix && f && fread(last,1,SECTOR,f) == SECTOR);
    assert(fread(prefix,1,PREFIX_BYTES,f) > (62 << 20) && feof(f));
    fclose(f);
    fs = vantfs_mount(&disk);
    assert(fs && fs->lookup(0,"edge") == 2);
    verify(2,"end",3);
    struct fs_info info;
    fs->info(&info);
    assert(info.version == 6 && info.sectors == LARGE_SECTORS && !info.degraded);
    unsigned end = 62 << 20;
    assert(file_size(1) == (int)end);
    memset(model,'B',PAGE_SIZE);
    assert(fs->write(1,end,model,PAGE_SIZE,0) == PAGE_SIZE);
    fs = vantfs_mount(&disk);
    assert(fs && file_size(1) == (int)(end+PAGE_SIZE));
    assert(fs->read(1,end-1,result,PAGE_SIZE+1) == PAGE_SIZE+1);
    assert(result[0] == 'A' && !memcmp(result+1,model,PAGE_SIZE));
    verify(2,"end",3);
    assert(!fs->remove(1) && !fs->remove(2));
    fs = vantfs_mount(&disk);
    assert(fs && !pages);
    fs->info(&info);
    assert(info.available == LARGE_SECTORS-2 && !info.nodes);
    vantfs_unmount_all();
    free(prefix);
    puts("v6 last sector on 8 GiB, growth past 62 MiB and reclamation passed");
}

static void maximum_file(const char *path)
{
    struct block disk = {LARGE_SECTORS,maximum_read,large_write,flush};
    FILE *f = fopen(path,"rb");
    prefix = calloc(65536,SECTOR);
    assert(prefix && f && fread(prefix,SECTOR,65536,f) > 0 && feof(f));
    fclose(f);
    fs = vantfs_mount(&disk);
    unsigned limit = 1u << 30;
    assert(fs && fs->lookup(0,"max") == 1 && file_size(1) == (int)limit);
    result[0] = 1;
    assert(fs->read(1,limit-1,result,2) == 1 && !result[0]);
    step = 0;
    assert(fs->write(1,limit,"x",1,0) == FULL && !step);
    vantfs_unmount_all();
    assert(!pages);
    free(prefix);
    puts("v6 1 GiB file, last byte and overflow rejection passed");
}

static unsigned char empty[2*SECTOR];

static void put32(unsigned char *dst, unsigned value)
{
    memcpy(dst,&value,4);
}

static void roots(unsigned char *header, unsigned sectors)
{
    put32(header+12,sectors);
    put32(header+4,0);
    put32(header+4,crc32_update(0,header,SECTOR));
    memcpy(header+SECTOR,header,SECTOR);
}

static void bad_parents(void)
{
    assert(!vfs_mkdir("a") && !vfs_mkdir("a/b"));
    assert(vfs_store("file","x",1,0) == 1);
    memcpy(snapshot,media,BYTES);
    // Three commits put the newest root in bank 1. Keep both CRCs valid.
    unsigned block;
    memcpy(&block,snapshot+SECTOR+32,4);
    assert(block >= 2 && block < BLOCKS);
    unsigned char *group = media+block*SECTOR;
    unsigned short invalid[] = {1,2,3,4,65535};
    for (unsigned i = 0; i < sizeof invalid/sizeof invalid[0]; ++i) {
        memcpy(media,snapshot+SECTOR,SECTOR);
        memcpy(group,&invalid[i],2);
        put32(media+36,crc32_update(0,group,SECTOR));
        roots(media,BLOCKS);
        assert(!vantfs_mount(&dev) && !pages);
    }
    memcpy(media,empty,sizeof empty);
    mount_disk();
    assert(!vfs_mkdir("child") && !vfs_mkdir("parent"));
    int writes = step;
    assert(fs->rename_node(3,0,"unused") == NOT_FOUND);
    assert(fs->rename_node(257,0,"absent") == NOT_FOUND);
    assert(fs->rename_node(65535,0,"invalid") == BAD_PATH);
    assert(fs->rename_node(1,65535,"invalid") == BAD_PATH);
    struct file_stat st;
    assert(fs->stat(257,&st) == NOT_FOUND && fs->stat(65535,&st) == BAD_PATH);
    assert(fs->remove(257) == NOT_FOUND && fs->remove(65535) == BAD_PATH);
    assert(fs->read(257,0,result,1) == NOT_FOUND);
    assert(fs->write(257,0,"z",1,1) == NOT_FOUND);
    assert(step == writes);
    assert(!vfs_rename("child","parent/child"));
    mount_disk();
    assert(!vfs_cd("parent/child") && vantfs_parent_steps == 2);
    memcpy(media,empty,sizeof empty);
    mount_disk();
    puts("forward references accepted, cycles and invalid parents rejected");
}

static void depth(void)
{
    char path[5000], name[] = "a";
    for (unsigned i = 1; i <= 2200; ++i) {
        name[0] = 'a'+i%26;
        int n = fs->create(i-1,name,DIR_NODE,NULL,0,(struct identity){0});
        assert(n == (int)i);
        if (i == 256 || i == 512 || i == 1024 || i == 2200) {
            reads = 0;
            mount_disk();
            assert(vantfs_parent_steps == i);
            printf("%u directories, %u first visits, %u reads, %d resident pages\n",
                   i,vantfs_parent_steps,reads,pages);
        }
    }
    vantfs_cache_clear(0);
    for (int i = 1; i <= 2200; ++i) {
        name[0] = 'a'+i%26;
        assert(!vfs_cd(name));
        memcpy(path+2*i-2,"/d\n",4);
        path[2*i-1] = name[0];
        if (i == 64 || i == 65 || i == 128 || i == 129 || i == 2200) {
            int before = pages;
            used = 0;
            assert(!vfs_pwd() && !strcmp(output,path) && pages == before);
        }
    }
    corrupt_read = 1;
    int before = pages;
    assert(vfs_pwd() == IO_ERROR && pages == before);
    corrupt_read = 0;
    used = 0;
    allowance = 1;
    assert(vfs_pwd() == FULL && !used && pages == before);
    memcpy(snapshot,media,BYTES);
    for (int i = 0; i <= 1; ++i) {
        allowance = i;
        assert(!vantfs_mount(&dev) && !pages && !memcmp(snapshot,media,BYTES));
    }
    allowance = -1;
    mount_disk();
    memcpy(media,empty,sizeof empty);
    mount_disk();
    puts("deep pwd, page cleanup and mount allocation failures passed");
}

// Model a retained root outside the live disk format. Validation reads
// every reachable sector. The allocator must skip the resulting set even
// after the live tree has dropped the last reference to a sector.
static void retained_root(void)
{
    struct block disk = dev;
    disk.sectors = 128;
    roots(media,disk.sectors);
    fs = vantfs_mount(&disk);
    assert(fs);
    char label[240];
    memset(label,'q',sizeof label-1);
    label[sizeof label-1] = 0;
    for (unsigned i = 0; i < 5*PAGE_SIZE; ++i) model[i] = i*13;
    assert(fs->create(0,label,FILE_NODE,model,PAGE_SIZE,(struct identity){0}) == 1);
    for (unsigned i = 1; i < 5; ++i)
        assert(fs->write(1,i*PAGE_SIZE,model+i*PAGE_SIZE,PAGE_SIZE,0) == PAGE_SIZE);
    memcpy(snapshot,media,disk.sectors*SECTOR);
    for (unsigned failure = 0; failure <= 5; ++failure) {
        memcpy(media,snapshot,disk.sectors*SECTOR);
        capture = 1;
        fs = vantfs_mount(&disk);
        capture = 0;
        assert(fs && fs->lookup(0,label) == 1);
        assert(fs->write(1,13,"0123",4,0) == 4);
        assert(fs->write(1,0,"z",1,1) == 1);
        assert(!fs->rename_node(1,0,"short") && !fs->remove(1));
        assert(fs->create(0,"new",FILE_NODE,model,PAGE_SIZE,(struct identity){0}) == 1);
        // More writes than the device has sectors force allocator wraparound.
        for (unsigned i = 0; i < 32; ++i)
            assert(fs->write(1,0,model+i,PAGE_SIZE,1) == PAGE_SIZE);
        struct fs_info before,after;
        fs->info(&before);
        struct pending *pending;
        assert(!fs->begin(&pending,0,"overflow",(struct identity){0}));
        int rc;
        do rc = fs->append(pending,model,PAGE_SIZE); while (rc == PAGE_SIZE);
        assert(rc == FULL && fs->finish(pending,1) == FULL);
        fs->info(&after);
        assert(before.available == after.available && fs->lookup(0,"overflow") == NOT_FOUND);
        // Inline replacement writes the inode and group, flushes, then
        // writes the root and flushes again. Fail each boundary in turn.
        step = 0;
        fail = failure;
        assert(fs->write(1,0,"x",1,1) == (failure ? IO_ERROR : 1));
        assert(step == (failure ? (int)failure : 5));
        fail = 0;
        for (unsigned i = 2; i < disk.sectors; ++i)
            if (vantfs_test_retained(i))
                assert(!memcmp(media+i*SECTOR,snapshot+i*SECTOR,SECTOR));
        memset(held,0,sizeof held);
        // Only restore the two headers. All other sectors stay as written.
        memcpy(media,snapshot,2*SECTOR);
        fs = vantfs_mount(&disk);
        assert(fs && fs->lookup(0,label) == 1);
        verify(1,model,5*PAGE_SIZE);
    }
    memset(model,0,5*PAGE_SIZE);
    memcpy(media,empty,sizeof empty);
    mount_disk();
    puts("retained root model passed reuse, full disk and write/flush failures");
}

static void contexts(void)
{
    vantfs_unmount_all();
    vfs_mount(NULL);
    roots(media,BLOCKS/2);
    memcpy(media+BYTES/2,media,2*SECTOR);
    assert(vfs_add_partition(&dev,1,0,BLOCKS/2));
    assert(vfs_add_partition(&dev,2,BLOCKS/2,BLOCKS/2));
    assert(!vfs_mkdir("a") && !vfs_mkdir("/p2/a"));
    assert(vfs_store("a/n","X",1,0) == 1 && vfs_store("/p2/a/n","Y",1,0) == 1);
    assert(!vfs_chmod("a/n",0600));
    struct files a,b;
    vfs_init_files(&a);
    vfs_set_actor((struct identity){7,8});
    vfs_init_files(&b);
    vfs_set_actor((struct identity){0});
    assert(!vfs_chdir(&a,"a") && !vfs_chdir(&b,"/p2/a"));
    assert(vfs_open(&b,"/a/n",0) == DENIED);
    int x = vfs_open(&a,"n",0), y = vfs_open(&b,"n",0);
    char c;
    assert(x == 3 && y == 3 && vfs_remove("a/n",0) == BUSY);
    assert(vfs_read(&a,x,&c,1) == 1 && c == 'X');
    assert(vfs_read(&b,y,&c,1) == 1 && c == 'Y');
    assert(!vfs_close(&a,x) && !vfs_remove("a/n",0));
    assert(vfs_store("a/n","Z",1,0) == 1 && vfs_read(&a,x,&c,1) == BAD_FD);
    assert(!vfs_remove("a/n",0) && vfs_remove("a",1) == BUSY);
    assert(!vfs_chdir(&a,"/"));
    assert(vfs_open(&a,"a/temp",STAGED) == 3);
    assert(vfs_remove("a",1) == BUSY);
    vfs_close_all(&a);
    assert(!vfs_remove("a",1) && vfs_remove("/p2/a/n",0) == BUSY);
    vfs_close_all(&b);
    assert(!vfs_remove("/p2/a/n",0) && !vfs_remove("/p2/a",1));
    vantfs_unmount_all();
    assert(!pages);
    memcpy(media,empty,sizeof empty);
    mount_disk();
    puts("independent volumes, identities, directory pins and descriptor reuse passed");
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    FILE *f = fopen(argv[1],"rb");
    assert(f && fread(media,1,BYTES,f) == BYTES);
    fclose(f);
    mount_disk();
    clock_t start = clock();
    for (unsigned j = 0; j < 10000; ++j) mount_disk();
    printf("10000 empty mounts: %.3f s, %d pages\n",
           (double)(clock()-start)/CLOCKS_PER_SEC,pages);
    memcpy(empty,media,sizeof empty);
    bad_parents();
    depth();
    contexts();
    retained_root();
    cache_checks();
    repeated_writes();
    failures();
    power_loss();
    layouts();
    staged_copy();
    density();
    permissions();
    rename_failures();
    links();
    boundaries();
    for (int cache = 0; cache <= 1; ++cache) {
        workload(0x7f31ae2u,cache);
        workload(0xa61e42d9u,cache);
    }
    fragmentation();
    memset(media,0,1024);
    assert(!vantfs_mount(&dev) && !pages);
    large_volume(argv[2]);
    maximum_file(argv[3]);
    return 0;
}
