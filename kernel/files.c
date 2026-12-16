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
    print(type == DIR_NODE ? "/\n" : "\n");
}

static void count(unsigned n)
{
    if (n >= 10) count(n / 10);
    console_putc('0' + n % 10);
}

static int command(char *line)
{
    char *cmd = token(&line);
    char *path = token(&line);
    if (equal(cmd,"df")) {
        if (*path) return BAD_PATH;
        struct fs_info s;
        int rc = vfs_info(&s);
        if (rc < 0) return rc;
        print("VantFS v2  generation "); count(s.generation);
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
    if (equal(cmd,"rm")) return vfs_remove(path,0);
    if (equal(cmd,"rmdir")) return vfs_remove(path,1);
    if (equal(cmd,"ls")) return vfs_list(*path ? path : ".",emit);
    if (equal(cmd,"pwd")) return *path ? BAD_PATH : vfs_pwd();
    if (equal(cmd,"cd")) return vfs_cd(*path ? path : "/");
    if (equal(cmd,"mkdir")) return vfs_mkdir(path);
    int cat = equal(cmd,"cat");
    if (!cat && !equal(cmd,"touch")) return -12;
    struct files files;
    for (unsigned i = 0; i < 8; ++i) files.slot[i].node = 0;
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

int vfs_command(char *line)
{
    static const char *const errors[] = {
        "", "No filesystem mounted", "Not found", "Invalid path or arguments",
        "Not a directory", "Is a directory", "Already exists", "No space",
        "Disk I/O error", "Bad descriptor", "Directory busy or not empty",
        "Filesystem is read-only"
    };
    int rc = command(line);
    if (rc == -12) return 0;
    if (rc < READ_ONLY) rc = IO_ERROR;
    if (rc < 0) { print(errors[-rc]); print("\n"); }
    return 1;
}
