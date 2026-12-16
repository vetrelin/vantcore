#pragma once
#include "block.h"

#define PATH_MAX_V 1024
#define NAME_MAX_V 255
enum { FILE_NODE = 1, DIR_NODE = 2 };
#include "syscall.h"
enum { NO_DISK = -1, NOT_FOUND = -2, BAD_PATH = -3, NOT_DIR = -4,
       IS_DIR = -5, EXISTS = -6, FULL = -7, IO_ERROR = -8, BAD_FD = -9, BUSY = -10, READ_ONLY = -11 };
struct file { unsigned node, offset, writable; };
struct files { struct file slot[8]; };
typedef void (*emit_fn)(const char *, int);
struct fs_info { unsigned sectors, available, nodes, limit, generation, degraded; };
struct fs_ops {
    void (*info)(struct fs_info *out);
    int (*lookup)(unsigned parent, const char *name);
    int (*create)(unsigned parent, const char *name, unsigned type, const void *src, unsigned len);
    int (*remove)(unsigned node);
    int (*size)(unsigned node);
    int (*kind)(unsigned node);
    unsigned (*parent)(unsigned node);
    int (*name)(unsigned node, char *out);
    int (*list)(unsigned node, emit_fn emit);
    int (*read)(unsigned node, unsigned offset, void *dst, unsigned len);
    int (*write)(unsigned node, unsigned offset, const void *src, unsigned len, int truncate);
};
const struct fs_ops *vantfs_mount(const struct block *disk);
int vfs_mount(const struct fs_ops *ops);
int vfs_mkdir(const char *path);
int vfs_remove(const char *path, int directory);
int vfs_cd(const char *path);
int vfs_info(struct fs_info *out);
int vfs_pwd(void);
int vfs_list(const char *path, emit_fn emit);
int vfs_open(struct files *files, const char *path, unsigned flags);
int vfs_close(struct files *files, int fd);
int vfs_read(struct files *files, int fd, void *dst, unsigned len);
int vfs_write(struct files *files, int fd, const void *src, unsigned len);
int vfs_command(char *line);
int vfs_store(const char *path, const void *data, unsigned len, int append);
