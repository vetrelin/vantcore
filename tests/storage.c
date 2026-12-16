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
    assert(fs);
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
    assert(events == 15); // 8 data, 2 indices, inode, group, flush, root, flush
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
    boundaries();
    workload();
    fragmentation();
    memset(media,0,1024);
    assert(!vantfs_mount(&dev) && !pages);
    return 0;
}
