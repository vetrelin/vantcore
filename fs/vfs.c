#include "vfs.h"
#include "trap.h"

static const struct fs_ops *fs;
static unsigned cwd;
int vfs_mount(const struct fs_ops *ops)
{
    fs = ops;
    cwd = 0;
    return fs != 0;
}

// Creation is allowed only at the final component of the path.
static int resolve(const char *path, int create, int exclusive)
{
    if (!fs) return NO_DISK;
    if (!path || !*path) return BAD_PATH;
    unsigned node = *path == '/' ? 0 : cwd;
    const char *p = path;
    for (;;) {
        while (*p == '/') ++p;
        if (!*p) return exclusive ? EXISTS : (int)node;
        char name[NAME_MAX_V+1];
        unsigned len = 0;
        while (*p && *p != '/') {
            if (len == NAME_MAX_V || *p <= ' ' || *p > '~' || p-path >= PATH_MAX_V)
                return BAD_PATH;
            name[len++] = *p++;
        }
        name[len] = 0;
        int slash = *p == '/';
        while (*p == '/') ++p;
        if (len == 1 && name[0] == '.') continue;
        if (len == 2 && name[0] == '.' && name[1] == '.') {
            node = fs->parent(node);
            continue;
        }
        int id = fs->lookup(node,name);
        if (id == NOT_FOUND && !*p && create) {
            if (slash && create != DIR_NODE) return NOT_DIR;
            return fs->create(node,name,create);
        }
        if (id < 0) return id;
        node = id;
        if (slash && fs->kind(node) != DIR_NODE) return NOT_DIR;
    }
}

int vfs_mkdir(const char *path)
{
    int n = resolve(path,DIR_NODE,1);
    return n < 0 ? n : 0;
}

static int directory(const char *path)
{
    int n = resolve(path,0,0);
    if (n < 0) return n;
    return fs->kind(n) == DIR_NODE ? n : NOT_DIR;
}

int vfs_cd(const char *path)
{
    int n = directory(path);
    if (n < 0) return n;
    cwd = n;
    return 0;
}

int vfs_pwd(void)
{
    if (!fs) return NO_DISK;
    unsigned chain[64], depth = 0;
    for (unsigned n = cwd; n; n = fs->parent(n)) {
        if (depth == 64) return BAD_PATH;
        chain[depth++] = n;
    }
    if (!depth) print("/");
    while (depth) {
        print("/");
        print(fs->name(chain[--depth]));
    }
    print("\n");
    return 0;
}

int vfs_list(const char *path, emit_fn emit)
{
    int n = directory(path);
    if (n < 0) return n;
    fs->list(n,emit);
    return 0;
}

static struct file *get(struct files *files, int fd)
{
    if (fd < 3 || fd >= 11 || !files->slot[fd-3].node) return 0;
    return &files->slot[fd-3];
}

int vfs_open(struct files *files, const char *path, unsigned flags)
{
    if ((flags & ~15u) || ((flags & OPEN_TRUNC) && !(flags & OPEN_WRITE))) return BAD_PATH;
    unsigned i = 0;
    while (i < 8 && files->slot[i].node) ++i;
    if (i == 8) return FULL;
    int n = resolve(path,flags & OPEN_CREATE ? FILE_NODE : 0,flags & OPEN_EXCL);
    if (n < 0) return n;
    if (fs->kind(n) != FILE_NODE) return IS_DIR;
    if (flags & OPEN_TRUNC) {
        int rc = fs->write(n,0,0,0,1);
        if (rc < 0) return rc;
    }
    files->slot[i] = (struct file){n,0,flags & OPEN_WRITE};
    return i+3;
}

int vfs_close(struct files *files, int fd)
{
    struct file *f = get(files,fd);
    if (!f) return BAD_FD;
    f->node = 0;
    return 0;
}

int vfs_read(struct files *files, int fd, void *dst, unsigned len)
{
    struct file *f = get(files,fd);
    if (!f) return BAD_FD;
    int rc = fs->read(f->node,f->offset,dst,len);
    if (rc > 0) f->offset += rc;
    return rc;
}

int vfs_write(struct files *files, int fd, const void *src, unsigned len)
{
    struct file *f = get(files,fd);
    if (!f || !f->writable) return BAD_FD;
    int rc = fs->write(f->node,f->offset,src,len,0);
    if (rc > 0) f->offset += rc;
    return rc;
}

// Shell only: no user file handles are live during removal.
int vfs_remove(const char *path, int dir)
{
    int n = resolve(path,0,0);
    if (n < 0) return n;
    if (!n || (unsigned)n == cwd) return BUSY;
    if (dir && fs->kind(n) != DIR_NODE) return NOT_DIR;
    if (!dir && fs->kind(n) != FILE_NODE) return IS_DIR;
    return fs->remove(n);
}

int vfs_store(const char *path, const void *data, unsigned len, int append)
{
    int n = resolve(path,FILE_NODE,0);
    if (n < 0) return n;
    if (fs->kind(n) != FILE_NODE) return IS_DIR;
    return fs->write(n,append ? fs->size(n) : 0,data,len,!append);
}
