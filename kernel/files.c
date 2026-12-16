#include "tasks.h"
#include "vfs.h"
#include "trap.h"
#include "console.h"

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static char *token(char **rest)
{
    char *start = *rest;
    while (**rest && **rest != ' ') ++*rest;
    if (**rest) *(*rest)++ = 0;
    while (**rest == ' ') ++*rest;
    return start;
}

static void emit(const char *name, int type)
{
    print(name);
    print(type == DIR_NODE ? "/\n" : type == LINK_NODE ? "@\n" : "\n");
}

static void count(unsigned long long n)
{
    if (n >= 10) count(n / 10);
    console_putc('0' + n % 10);
}

static int number(const char *s, unsigned base, unsigned *out)
{
    if (!*s) return BAD_PATH;
    unsigned n = 0;
    while (*s) {
        unsigned digit = *s++ - '0';
        if (digit >= base || n > (~0u-digit)/base) return BAD_PATH;
        n = n*base+digit;
    }
    *out = n;
    return 0;
}

static void stamp(unsigned long long time)
{
    if (time) count(time);
    else print("unknown");
}

static int show_stat(const char *path)
{
    struct file_stat st;
    int rc = vfs_stat(path,&st);
    if (rc < 0) return rc;
    print(st.type == DIR_NODE ? "Directory" : st.type == LINK_NODE ? "Symlink" : "File");
    print("  inode "); count(st.id);
    print("  size "); count(st.size);
    print(" B\nMode 0");
    for (int i = 6; i >= 0; i -= 3) console_putc('0' + ((st.attr.mode >> i) & 7));
    print("  UID "); count(st.attr.owner.uid);
    print("  GID "); count(st.attr.owner.gid);
    print("\nmtime "); stamp(st.attr.mtime);
    print("  ctime "); stamp(st.attr.ctime);
    print("\n");
    return 0;
}

enum { UNKNOWN_COMMAND = -100 };
static int command(char *line)
{
    char *cmd = token(&line);
    char *path = token(&line);
    if (equal(cmd,"id")) {
        if (*path) return BAD_PATH;
        struct identity id = vfs_actor();
        print("UID "); count(id.uid); print("  GID "); count(id.gid); print("\n");
        return 0;
    }
    if (equal(cmd,"ln")) {
        if (!equal(path,"-s")) return BAD_PATH;
        char *target = token(&line);
        char *dst = token(&line);
        return *line ? BAD_PATH : vfs_symlink(target,dst);
    }
    if (equal(cmd,"chmod")) {
        unsigned mode;
        char *dst = token(&line);
        if (*line || number(path,8,&mode) || mode > 0777) return BAD_PATH;
        return vfs_chmod(dst,mode);
    }
    if (equal(cmd,"chown")) {
        struct identity owner;
        char *group = token(&line);
        char *dst = token(&line);
        if (*line || number(path,10,&owner.uid) || number(group,10,&owner.gid))
            return BAD_PATH;
        return vfs_chown(dst,owner);
    }
    if (equal(cmd,"mv")) {
        char *dst = token(&line);
        return *line ? BAD_PATH : vfs_rename(path,dst);
    }
    if (equal(cmd,"df")) {
        if (*path) return BAD_PATH;
        struct fs_info s;
        int rc = vfs_info(&s);
        if (rc < 0) return rc;
        print("VantFS v4  generation "); count(s.generation);
        print(s.degraded ? "  read-only\n" : "\n");
        count(s.available); print("/"); count(s.sectors); print(" sectors free (512 B)\n");
        count(s.nodes); print("/"); count(s.limit); print(" nodes used\n");
        return 0;
    }
    int append = equal(cmd,"append");
    if (append || equal(cmd,"write")) {
        unsigned len = 0;
        while (line[len]) ++len;
        if (!len) return BAD_PATH;
        line[len++] = '\n';
        return vfs_store(path,line,len,append);
    }
    if (equal(cmd,"cp")) {
        char *dst = token(&line);
        if (!*path || !*dst || *line) return BAD_PATH;
        return copy_task(path,dst);
    }
    if (*line) return BAD_PATH;
    if (equal(cmd,"stat")) return show_stat(path);
    if (equal(cmd,"readlink")) {
        char buf[PATH_MAX_V];
        int rc = vfs_readlink(path,buf);
        if (rc < 0) return rc;
        print(buf); print("\n");
        return 0;
    }
    if (equal(cmd,"rm")) return vfs_remove(path,0);
    if (equal(cmd,"rmdir")) return vfs_remove(path,1);
    if (equal(cmd,"ls")) return vfs_list(*path ? path : ".",emit);
    if (equal(cmd,"pwd")) return *path ? BAD_PATH : vfs_pwd();
    if (equal(cmd,"cd")) return vfs_cd(*path ? path : "/");
    if (equal(cmd,"mkdir")) return vfs_mkdir(path);
    int cat = equal(cmd,"cat");
    if (!cat && !equal(cmd,"touch")) return UNKNOWN_COMMAND;
    struct files files;
    vfs_init_files(&files);
    int fd = vfs_open(&files,path,cat ? 0 : OPEN_CREATE);
    if (fd < 0) return fd;
    int rc = 0;
    if (cat) {
        char buf[SECTOR];
        int newline = 1;
        while ((rc = vfs_read(&files,fd,buf,sizeof buf)) > 0) {
            for (int i = 0; i < rc; ++i) console_putc(buf[i]);
            newline = buf[rc-1] == '\n';
        }
        if (!newline) print("\n");
    }
    vfs_close(&files,fd);
    return rc;
}

// Diagnostic console only. Run one command with a restricted identity.
// There is no user-mode system call for changing credentials.
static int run_as(char *args)
{
    struct identity saved = vfs_actor(), actor;
    if (saved.uid) return DENIED;
    char *uid = token(&args);
    char *gid = token(&args);
    if (number(uid,10,&actor.uid) || number(gid,10,&actor.gid) || !*args)
        return BAD_PATH;
    if (args[0] == 'c' && args[1] == 'd' && (!args[2] || args[2] == ' ')) return BAD_PATH;
    vfs_set_actor(actor);
    int rc = command(args);
    vfs_set_actor(saved);
    return rc;
}

int vfs_command(char *line)
{
    static const char *const errors[] = {
        "", "No filesystem mounted", "Not found", "Invalid path or arguments",
        "Not a directory", "Is a directory", "Already exists", "No space",
        "Disk I/O error", "Bad descriptor", "Directory busy or not empty",
        "Filesystem is read-only", "Permission denied", "Too many symbolic links",
        "Not a symbolic link"
    };
    int rc = line[0] == 'a' && line[1] == 's' && line[2] == ' ' ? run_as(line+3) : command(line);
    if (rc == UNKNOWN_COMMAND) return 0;
    if (rc < NOT_LINK) rc = IO_ERROR;
    if (rc < 0) { print(errors[-rc]); print("\n"); }
    return 1;
}
