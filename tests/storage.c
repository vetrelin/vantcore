// Host-side tests link the actual filesystem, replacing only the block device.
#include "vfs.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "memory.h"

enum { BLOCKS = 8192, BYTES = SECTOR*BLOCKS };
static unsigned char media[BYTES], snapshot[BYTES], model[BYTES], result[BYTES];
static int step, fail, torn, pages;
static const struct fs_ops *fs;

// vfs_pwd is the only VFS routine using the console.
void print(const char *s) { (void)s; }

void *page_alloc(void)
{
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

static int read_block(unsigned long b, void *p)
{
    assert(b < BLOCKS);
    memcpy(p,media+b*SECTOR,SECTOR);
    return 1;
}

static int write_block(unsigned long b, const void *p)
{
    assert(b < BLOCKS);
    if (++step == fail) {
        memcpy(media+b*SECTOR,p,torn);
        return 0;
    }
    memcpy(media+b*SECTOR,p,SECTOR);
    return 1;
}

static int flush(void) { return ++step != fail; }
static struct block dev = {BLOCKS,read_block,write_block,flush};

static void mount_disk(void)
{
    fs = vantfs_mount(&dev);
    assert(fs && vfs_mount(fs));
    step = fail = 0;
}

static void verify(unsigned n, const void *data, unsigned len)
{
    assert(fs->size(n) == (int)len);
    assert(fs->read(n,0,result,len+1) == (int)len);
    assert(!memcmp(result,data,len));
}

static void failures(void)
{
    unsigned char buf[4096];
    memset(buf,0x55,sizeof buf);
    int n = fs->create(0,"item",FILE_NODE,"before",6);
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
            if (fs->size(n) == 6) verify(n,"before",6);
            else verify(n,buf,sizeof buf);
        }
    }
    memcpy(media,snapshot,BYTES);
    mount_disk();
    assert(fs->remove(n) == 0);
    printf("%d fault injections passed\n", events*5);
}

static void layouts(void)
{
    // At each promotion, keep the old prefix and trim all blocks on truncate.
    const unsigned limits[] = {248,31*SECTOR,31*64*SECTOR};
    for (unsigned i = 0; i < sizeof limits/sizeof limits[0]; ++i) {
        unsigned end = limits[i];
        for (unsigned j = 0; j < end+PAGE_SIZE; ++j) model[j] = (j*23+17)%251;
        int n = fs->create(0,"prefix",FILE_NODE,NULL,0);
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
            return rc;
        }
        assert(rc == (int)len);
    }
    return vfs_commit(&files,fd);
}

static void staged_copy(void)
{
    unsigned len = 17*1024+53;
    int n = fs->create(0,"src",FILE_NODE,"source",6);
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
    assert(before.available == after.available && pages == 2);
    assert(fs->lookup(0,"dst") == NOT_FOUND);

    // Competing exclusive creations must never overwrite a committed file.
    fd = vfs_open(&files,"dst",STAGED);
    int other = vfs_open(&files,"dst",STAGED);
    assert(fd >= 3 && other >= 3);
    assert(vfs_write(&files,other,model,1024) == 1024);
    assert(vfs_commit(&files,fd) == 0 && vfs_commit(&files,other) == EXISTS);
    assert(fs->size(2) == 0 && !fs->remove(2));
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
            assert(pages == 2 && fs->lookup(0,"dst") == NOT_FOUND);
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
    for (int i = 0; i < 1920; ++i) {
        snprintf(name,sizeof name,"item%d",i);
        assert(fs->create(0,name,FILE_NODE,"hello\n",6) == i+1);
    }
    assert(fs->create(0,"extra",FILE_NODE,NULL,0) == FULL);
    fs->info(&s);
    assert(s.available == BLOCKS-2-60-1920 && pages == 10);
    mount_disk();
    for (int i = 1919; i >= 0; --i) {
        snprintf(name,sizeof name,"item%d",i);
        assert(fs->lookup(0,name) == i+1);
        verify(i+1,"hello\n",6);
        assert(!fs->remove(i+1));
        assert(fs->lookup(0,name) == NOT_FOUND);
    }
    fs->info(&s);
    assert(!s.nodes && s.available == BLOCKS-2 && pages == 1);
    puts("1920 small files: 1980 sectors plus two roots, cache released");
}

static void boundaries(void)
{
    unsigned len = 2*1024*1024 + 4096;
    unsigned n = fs->create(0,"large",FILE_NODE,NULL,0);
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

static unsigned seed = 0x7f31ae2u;

static unsigned sample(unsigned bound)
{
    seed = seed*1664525u+1013904223u;
    return (seed >> 8) % bound;
}

static void workload(void)
{
    // Compare writes against independent byte arrays, including after remount.
    enum { FILES = 20, CAP = 64*1024 };
    unsigned ids[FILES] = {0}, sizes[FILES] = {0};
    for (unsigned i = 0; i < 3000; ++i) {
        unsigned k = sample(FILES);
        unsigned char *expected = model+k*CAP;
        char name[16];
        snprintf(name,sizeof name,"data%u",k);
        if (!ids[k]) {
            int n = fs->create(0,name,FILE_NODE,NULL,0);
            assert(n > 0);
            ids[k] = n;
            sizes[k] = 0;
        } else if (!sample(11)) {
            assert(!fs->remove(ids[k]));
            ids[k] = 0;
            assert(fs->lookup(0,name) == NOT_FOUND);
            continue;
        }
        unsigned truncate = !sample(13) || sizes[k] > CAP-PAGE_SIZE;
        unsigned off = truncate ? 0 : (sample(2) ? sizes[k] : sample(sizes[k]+1));
        unsigned len = sample(PAGE_SIZE)+1;
        for (unsigned j = 0; j < len; ++j) expected[off+j] = sample(256);
        assert(fs->write(ids[k],off,expected+off,len,truncate) == (int)len);
        if (truncate || off+len > sizes[k]) sizes[k] = off+len;
        if (!(i%47)) {
            struct fs_info before, after;
            fs->info(&before);
            mount_disk();
            fs->info(&after);
            assert(before.available == after.available && before.nodes == after.nodes);
            assert(!after.degraded);
        }
        assert(fs->lookup(0,name) == (int)ids[k]);
        verify(ids[k],expected,sizes[k]);
    }
    for (unsigned k = 0; k < FILES; ++k)
        if (ids[k]) assert(!fs->remove(ids[k]));
    struct fs_info s;
    fs->info(&s);
    assert(!s.nodes && s.available == BLOCKS-2);
    printf("3000 mixed operations passed, all blocks reclaimed\n");
}

static void fragmentation(void)
{
    // Fill with small files. After removing alternate files there is enough
    // room in aggregate but no contiguous run for the replacement payload.
    unsigned n = 0;
    for (;;) {
        char name[16];
        snprintf(name,sizeof name,"f%u",n);
        int rc = fs->create(0,name,FILE_NODE,model,4096);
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

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *f = fopen(argv[1],"rb");
    assert(f && fread(media,1,BYTES,f) == BYTES);
    fclose(f);
    mount_disk();
    failures();
    layouts();
    staged_copy();
    density();
    boundaries();
    workload();
    fragmentation();
    memset(media,0,1024);
    assert(!vantfs_mount(&dev) && !pages);
    return 0;
}
