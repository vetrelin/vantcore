#include "vfs.h"
#include "memory.h"
#include "kstring.h"
#include "trap.h"

static const struct fs_ops *fs;
static unsigned cwd, cwd_volume, selected, mounted;
static char labels[MAX_VOLUMES][5];
static const char *prompt_path;

static void select_volume(unsigned index)
{
    selected = index;
    vantfs_select(index);
}

static int mount_point(const char *name)
{
    for (unsigned i = 1; i < mounted; ++i) {
        unsigned j = 0;
        while (labels[i][j] && labels[i][j] == name[j]) ++j;
        if (!labels[i][j] && !name[j]) return i;
    }
    return 0;
}

void vfs_mounts(void)
{
    for (unsigned i = 0; i < mounted; ++i) {
        print(labels[i][0] ? labels[i] : "raw");
        print(" /");
        if (i) print(labels[i]);
        print("\n");
    }
}

// Boot only. Preserve existing root entries instead of hiding them.
int vfs_add_partition(const struct block *dev, unsigned slot, unsigned long start,
                      unsigned long length)
{
    if (mounted == MAX_VOLUMES || !slot || slot > 128) return 0;
    char *label = labels[mounted];
    *label++ = 'p';
    if (slot >= 100) *label++ = '1';
    if (slot >= 10) *label++ = '0'+slot/10%10;
    *label++ = '0'+slot%10;
    *label = 0;
    select_volume(0);
    if (mounted && fs->lookup(0,labels[mounted]) != NOT_FOUND) return 0;
    const struct fs_ops *ops = vantfs_attach(mounted,dev,start,length);
    select_volume(0);
    if (!ops) return 0;
    ++mounted;
    fs = ops;
    return 1;
}

static struct identity actor;
static struct files *tables;

struct identity vfs_actor(void) { return actor; }
void vfs_set_actor(struct identity id) { actor = id; }

int vfs_mount(const struct fs_ops *ops)
{
    fs = ops;
    cwd = cwd_volume = 0;
    prompt_path = 0;
    mounted = !!ops;
    labels[0][0] = 0;
    select_volume(0);
    actor = (struct identity){0};
    return fs != 0;
}

enum { SEARCH = 1, WRITE = 2, READ = 4, MAX_LINKS = 16 };

static int allowed(unsigned n, struct identity who, unsigned mask)
{
    if (!who.uid) return 0;
    struct file_stat st;
    int rc = fs->stat(n,&st);
    if (rc < 0) return rc;
    unsigned shift = who.uid == st.attr.owner.uid ? 6 :
                     who.gid == st.attr.owner.gid ? 3 : 0;
    return ((st.attr.mode >> shift) & mask) == mask ? 0 : DENIED;
}

struct target {
    unsigned dir;
    char name[NAME_MAX_V+1];
    int slash;
};

static int path_length(const char *s)
{
    if (!s || !*s) return BAD_PATH;
    unsigned len = 0;
    while (s[len]) {
        if (len >= PATH_MAX_V-1 || s[len] <= ' ' || s[len] > '~') return BAD_PATH;
        ++len;
    }
    return len;
}

// Only a missing final component produces a usable creation target.
// Relative links restart in the link's directory. Keep the unconsumed suffix
// in a second buffer so link chains never grow the kernel stack.
static int resolve_from(const struct files *files, const char *path,
                        int follow, struct target *leaf)
{
    if (!fs) return NO_DISK;
    int len = path_length(path);
    if (len < 0) return len;
    char work[2][PATH_MAX_V];
    struct identity who = files ? files->actor : actor;
    unsigned node = files ? files->cwd : cwd, links = 0;
    if (*path == '/') node = 0;
    select_volume(*path == '/' ? 0 : files ? files->volume : cwd_volume);
    const char *p = path;
    for (;;) {
        while (*p == '/') ++p;
        if (!*p) return node;
        int rc = allowed(node,who,SEARCH);
        if (rc < 0) return rc;
        char name[NAME_MAX_V+1];
        unsigned count = 0;
        while (*p && *p != '/') {
            if (count == NAME_MAX_V) return BAD_PATH;
            name[count++] = *p++;
        }
        name[count] = 0;
        const char *suffix = p;
        while (*p == '/') ++p;
        if (count == 1 && name[0] == '.') continue;
        if (count == 2 && name[0] == '.' && name[1] == '.') {
            if (!node && selected) select_volume(0);
            else node = fs->parent(node);
            continue;
        }
        if (!node && !selected && mounted > 1) {
            int index = mount_point(name);
            if (index) {
                select_volume(index);
                continue;
            }
        }
        int id = fs->lookup(node,name);
        if (id > 0 && fs->kind(id) == LINK_NODE && (follow || *p)) {
            if (links == MAX_LINKS) return LINK_LOOP;
            char *buf = work[links++ & 1];
            int bytes = fs->read(id,0,buf,PATH_MAX_V-1);
            if (bytes <= 0) return IO_ERROR;
            for (; *suffix; ++suffix) {
                if (bytes == PATH_MAX_V-1) return BAD_PATH;
                buf[bytes++] = *suffix;
            }
            buf[bytes] = 0;
            if (*buf == '/') { node = 0; select_volume(0); }
            p = buf;
            continue;
        }
        if (!*p && leaf) {
            leaf->dir = node;
            leaf->slash = *suffix == '/';
            memcpy(leaf->name,name,count+1);
        }
        if (id < 0) return id;
        node = id;
        if (*suffix == '/' && fs->kind(node) != DIR_NODE) return NOT_DIR;
    }
}

static int resolve(const char *path, int follow, struct target *leaf)
{
    return resolve_from(0,path,follow,leaf);
}

static int can_insert(struct target *t, unsigned type, struct identity who)
{
    if (!t->name[0]) return NOT_FOUND;
    if (t->slash && type != DIR_NODE) return NOT_DIR;
    return allowed(t->dir,who,WRITE | SEARCH);
}

static int make_node(const char *path, unsigned type, const void *data, unsigned len)
{
    struct target t = {0};
    int n = resolve(path,0,&t);
    if (n != NOT_FOUND) return n < 0 ? n : EXISTS;
    int rc = can_insert(&t,type,actor);
    if (rc < 0) return rc;
    rc = fs->create(t.dir,t.name,type,data,len,actor);
    return rc < 0 ? rc : 0;
}

int vfs_mkdir(const char *path) { return make_node(path,DIR_NODE,0,0); }

int vfs_symlink(const char *target, const char *path)
{
    int len = path_length(target);
    if (len < 0) return len;
    return make_node(path,LINK_NODE,target,len);
}

int vfs_readlink(const char *path, char *out)
{
    int n = resolve(path,0,0);
    if (n < 0) return n;
    if (fs->kind(n) != LINK_NODE) return NOT_LINK;
    int len = fs->read(n,0,out,PATH_MAX_V-1);
    if (len < 0) return len;
    out[len] = 0;
    return 0;
}

int vfs_stat(const char *path, struct file_stat *out)
{
    int n = resolve(path,0,0);
    return n < 0 ? n : fs->stat(n,out);
}

int vfs_chmod(const char *path, unsigned mode)
{
    int n = resolve(path,1,0);
    if (n < 0) return n;
    if (!n) return DENIED;
    struct file_stat st;
    int rc = fs->stat(n,&st);
    if (rc < 0) return rc;
    if (actor.uid && actor.uid != st.attr.owner.uid) return DENIED;
    st.attr.mode = mode;
    return fs->setattr(n,&st.attr);
}

int vfs_chown(const char *path, struct identity owner)
{
    if (actor.uid) return DENIED;
    int n = resolve(path,1,0);
    if (n < 0) return n;
    if (!n) return DENIED;
    struct file_stat st;
    int rc = fs->stat(n,&st);
    if (rc < 0) return rc;
    st.attr.owner = owner;
    return fs->setattr(n,&st.attr);
}

int vfs_rename(const char *src, const char *dst)
{
    struct target from = {0}, to = {0};
    int n = resolve(src,0,&from);
    if (n < 0) return n;
    if (!from.name[0]) return BAD_PATH;
    int rc = allowed(from.dir,actor,WRITE | SEARCH);
    if (rc < 0) return rc;
    unsigned source = selected;
    int next = resolve(dst,0,&to);
    if ((next >= 0 || next == NOT_FOUND) && selected != source) return CROSS_VOLUME;
    if (next != NOT_FOUND) return next == n ? 0 : next < 0 ? next : EXISTS;
    rc = can_insert(&to,fs->kind(n),actor);
    if (rc < 0) return rc;
    rc = fs->rename_node(n,to.dir,to.name);
    if (!rc && selected == cwd_volume && fs->kind(n) == DIR_NODE)
        prompt_path = 0; // A parent of the working directory may have moved.
    return rc;
}

static int directory(const char *path, unsigned access)
{
    int n = resolve(path,1,0);
    if (n < 0) return n;
    if (fs->kind(n) != DIR_NODE) return NOT_DIR;
    int rc = allowed(n,actor,access);
    return rc < 0 ? rc : n;
}

int vfs_cd(const char *path)
{
    int n = directory(path,SEARCH);
    if (n < 0) return n;
    cwd = n;
    cwd_volume = selected;
    prompt_path = 0;
    return 0;
}

int vfs_info(struct fs_info *out)
{
    if (!fs) return NO_DISK;
    select_volume(cwd_volume);
    fs->info(out);
    return 0;
}

// Cache only the visible suffix. Printing a prompt must not refill a cleared
// read cache, or add disk reads to commands such as bench and cache.
const char *vfs_prompt_path(void)
{
    static char buffer[65];
    if (!fs) return 0;
    if (prompt_path) return prompt_path;
    select_volume(cwd_volume);
    char *p = buffer + sizeof buffer - 1;
    unsigned n = cwd;
    if (!n && !cwd_volume) return "/";
    for (;;) {
        char name[NAME_MAX_V+1];
        const char *part = labels[cwd_volume];
        if (n) {
            if (fs->name(n,name) < 0) return "?";
            part = name;
        }
        unsigned len = 0;
        while (part[len]) ++len;
        if (len + 1 > (unsigned)(p-buffer)) {
            while (p > buffer) *--p = part[--len];
            memcpy(buffer,"...",3);
            break;
        }
        while (len) *--p = part[--len];
        *--p = '/';
        if (!n) break;
        n = fs->parent(n);
        if (!n && !cwd_volume) break;
    }
    prompt_path = p;
    return p;
}

// Short paths use 256 bytes. For deeper paths, push node IDs into
// temporary pages. Collect all IDs before emitting the first character.
struct path_page {
    struct path_page *next;
    unsigned short id[(PAGE_SIZE-sizeof(void *))/sizeof(unsigned short)];
};

static int print_names(const unsigned short *ids, unsigned count)
{
    char name[NAME_MAX_V+1];
    while (count) {
        if (fs->name(ids[--count],name) < 0) return IO_ERROR;
        print("/");
        print(name);
    }
    return 0;
}

int vfs_pwd(void)
{
    if (!fs) return NO_DISK;
    select_volume(cwd_volume);
    unsigned short local[128];
    struct path_page *head = 0;
    unsigned used = 0, count = 0;
    const unsigned capacity = sizeof head->id / sizeof head->id[0];
    int rc = 0;
    for (unsigned n = cwd; n; n = fs->parent(n)) {
        if (used < sizeof local / sizeof local[0]) {
            local[used++] = n;
            continue;
        }
        if (!head || count == capacity) {
            struct path_page *page = page_alloc();
            if (!page) { rc = FULL; break; }
            page->next = head;
            head = page;
            count = 0;
        }
        head->id[count++] = n;
    }
    if (!rc && cwd_volume) {
        print("/");
        print(labels[cwd_volume]);
    } else if (!cwd) print("/");
    while (head) {
        if (!rc) rc = print_names(head->id,count);
        struct path_page *next = head->next;
        page_free(head);
        head = next;
        count = capacity;
    }
    if (!rc) rc = print_names(local,used);
    if (!rc) print("\n");
    return rc;
}

int vfs_list(const char *path, emit_fn emit)
{
    int n = directory(path,READ);
    if (n < 0) return n;
    int rc = fs->list(n,emit);
    if (!rc && !n && !selected)
        for (unsigned i = 1; i < mounted; ++i) emit(labels[i],DIR_NODE);
    return rc;
}

void vfs_init_files(struct files *files)
{
    files->actor = actor;
    files->cwd = cwd;
    files->volume = cwd_volume;
    files->next = tables;
    tables = files;
    for (unsigned i = 0; i < 8; ++i) files->slot[i] = (struct file){0};
}

int vfs_chdir(struct files *files, const char *path)
{
    int n = resolve_from(files,path,1,0);
    if (n < 0) return n;
    if (fs->kind(n) != DIR_NODE) return NOT_DIR;
    int rc = allowed(n,files->actor,SEARCH);
    if (rc < 0) return rc;
    files->cwd = n;
    files->volume = selected;
    return 0;
}

static int active(struct file *f) { return f->node || f->pending; }

static struct file *get(struct files *files, int fd)
{
    if (fd < 3 || fd >= 11 || !active(&files->slot[fd-3])) return 0;
    select_volume(files->slot[fd-3].volume);
    return &files->slot[fd-3];
}

int vfs_open(struct files *files, const char *path, unsigned flags)
{
    int staged = flags & OPEN_STAGED;
    if (staged && flags != (OPEN_STAGED|OPEN_CREATE|OPEN_WRITE|OPEN_EXCL)) return BAD_PATH;
    if ((flags & ~(unsigned)OPEN_MASK) || ((flags & OPEN_TRUNC) && !(flags & OPEN_WRITE))) return BAD_PATH;
    unsigned i = 0;
    while (i < 8 && active(&files->slot[i])) ++i;
    if (i == 8) return FULL;
    struct target t = {0};
    struct identity who = files->actor;
    int n = resolve_from(files,path,!(flags & OPEN_EXCL),&t);
    if (n == NOT_FOUND && (flags & OPEN_CREATE)) {
        int rc = can_insert(&t,FILE_NODE,who);
        if (rc < 0) return rc;
        if (staged) {
            struct file *f = &files->slot[i];
            rc = fs->begin(&f->pending,t.dir,t.name,who);
            if (rc < 0) return rc;
            f->volume = selected;
            f->writable = 1;
            f->node = t.dir;
            return i+3;
        }
        n = fs->create(t.dir,t.name,FILE_NODE,0,0,who);
    } else if (n >= 0 && (flags & OPEN_EXCL)) return EXISTS;
    if (n < 0) return n;
    if (fs->kind(n) != FILE_NODE) return IS_DIR;
    int access = allowed(n,who,flags & OPEN_WRITE ? WRITE : READ);
    if (access < 0) return access;
    if (flags & OPEN_TRUNC) {
        int rc = fs->write(n,0,0,0,1);
        if (rc < 0) return rc;
    }
    files->slot[i] = (struct file){.node=n,.volume=selected,.writable=flags & OPEN_WRITE};
    return i+3;
}

int vfs_close(struct files *files, int fd)
{
    struct file *f = get(files,fd);
    if (!f) return BAD_FD;
    int rc = f->pending ? fs->finish(f->pending,0) : 0;
    *f = (struct file){0};
    return rc;
}

void vfs_close_all(struct files *files)
{
    for (int fd = 3; fd < 11; ++fd)
        if (get(files,fd)) vfs_close(files,fd);
    struct files **link = &tables;
    while (*link && *link != files) link = &(*link)->next;
    if (*link) *link = files->next;
    files->next = 0;
}

// Commit always consumes a staged descriptor. A normal close discards it.
int vfs_commit(struct files *files, int fd)
{
    struct file *f = get(files,fd);
    if (!f || !f->pending) return BAD_FD;
    int rc = allowed(f->node,files->actor,WRITE | SEARCH);
    if (rc < 0) fs->finish(f->pending,0);
    else rc = fs->finish(f->pending,1);
    *f = (struct file){0};
    return rc;
}

int vfs_read(struct files *files, int fd, void *dst, unsigned len)
{
    struct file *f = get(files,fd);
    if (!f || f->writable) return BAD_FD;
    int rc = fs->read(f->node,f->offset,dst,len);
    if (rc > 0) f->offset += rc;
    return rc;
}

int vfs_write(struct files *files, int fd, const void *src, unsigned len)
{
    struct file *f = get(files,fd);
    if (!f || !f->writable) return BAD_FD;
    if (f->pending) return fs->append(f->pending,src,len);
    int rc = fs->write(f->node,f->offset,src,len,0);
    if (rc > 0) f->offset += rc;
    return rc;
}

// Do not recycle a node while a table refers to it. Staged descriptors
// pin their destination directory until commit or close.
static int pinned(unsigned n)
{
    for (struct files *t = tables; t; t = t->next) {
        if (t->volume == selected && t->cwd == n) return 1;
        for (unsigned i = 0; i < 8; ++i)
            if (t->slot[i].volume == selected && t->slot[i].node == n) return 1;
    }
    return 0;
}

int vfs_remove(const char *path, int dir)
{
    struct target t = {0};
    int n = resolve(path,0,&t);
    if (n < 0) return n;
    if (!n || (selected == cwd_volume && (unsigned)n == cwd)) return BUSY;
    if (!t.name[0]) return BAD_PATH;
    if (dir && fs->kind(n) != DIR_NODE) return NOT_DIR;
    if (!dir && fs->kind(n) == DIR_NODE) return IS_DIR;
    int rc = allowed(t.dir,actor,WRITE | SEARCH);
    if (rc < 0) return rc;
    return pinned(n) ? BUSY : fs->remove(n);
}

int vfs_store(const char *path, const void *data, unsigned len, int append)
{
    struct target t = {0};
    int n = resolve(path,1,&t);
    if (n == NOT_FOUND) {
        int rc = can_insert(&t,FILE_NODE,actor);
        if (rc < 0) return rc;
        rc = fs->create(t.dir,t.name,FILE_NODE,data,len,actor);
        return rc < 0 ? rc : (int)len;
    }
    if (n < 0) return n;
    if (fs->kind(n) != FILE_NODE) return IS_DIR;
    int rc = allowed(n,actor,WRITE);
    if (rc < 0) return rc;
    struct file_stat st;
    if (append && (rc = fs->stat(n,&st)) < 0) return rc;
    return fs->write(n,append ? st.size : 0,data,len,!append);
}
