#pragma once
#include "block.h"

#define PATH_MAX_V 1024
#define NAME_MAX_V 255
enum { FILE_NODE = 1, DIR_NODE = 2, LINK_NODE = 3 };
#include "syscall.h"
struct identity { unsigned uid, gid; };
struct attributes {
    struct identity owner;
    unsigned mode, reserved;
    unsigned long long mtime, ctime;
};
struct file_stat {
    unsigned id, type, size;
    struct attributes attr;
};
struct pending;
struct file {
    unsigned node, offset, writable, volume;
    struct pending *pending;
};
// Keep a table at a stable address from vfs_init_files to vfs_close_all.
struct files {
    struct file slot[8];
    struct identity actor;
    unsigned cwd, volume;
    struct files *next;
};
typedef void (*emit_fn)(const char *, int);
struct fs_info { unsigned sectors, available, nodes, limit, generation, degraded, version; };
struct fs_ops {
    void (*info)(struct fs_info *out);
    int (*lookup)(unsigned parent, const char *name);
    int (*create)(unsigned parent, const char *name, unsigned type, const void *src, unsigned len,
                  struct identity owner);
    // Staged creations stay unnamed on disk until finish(..., 1).
    int (*begin)(struct pending **out, unsigned parent, const char *name, struct identity owner);
    int (*append)(struct pending *p, const void *src, unsigned len);
    int (*finish)(struct pending *p, int commit);
    int (*remove)(unsigned node);
    int (*stat)(unsigned node, struct file_stat *out);
    int (*setattr)(unsigned node, const struct attributes *attr);
    int (*rename_node)(unsigned node, unsigned dir, const char *name);
    int (*kind)(unsigned node);
    unsigned (*parent)(unsigned node);
    int (*name)(unsigned node, char *out);
    int (*list)(unsigned node, emit_fn emit);
    int (*read)(unsigned node, unsigned offset, void *dst, unsigned len);
    int (*write)(unsigned node, unsigned offset, const void *src, unsigned len, int truncate);
};
struct cache_stats {
    unsigned long hits, misses, evictions;
    unsigned pages, enabled;
};
struct cache_stats vantfs_cache_stats(void);
void vantfs_cache_clear(int enabled);
const struct fs_ops *vantfs_mount(const struct block *disk);
enum { MAX_VOLUMES = 4 };
const struct fs_ops *vantfs_attach(unsigned index, const struct block *dev,
                                   unsigned long start, unsigned long length);
void vantfs_select(unsigned index);
void vantfs_unmount_all(void);
int vfs_mount(const struct fs_ops *ops);
int vfs_mount_disk(const struct block *dev);
int vfs_add_partition(const struct block *dev, unsigned slot, unsigned long start,
                      unsigned long length);
void vfs_mounts(void);
struct identity vfs_actor(void);
void vfs_set_actor(struct identity actor);
int vfs_stat(const char *path, struct file_stat *out);
int vfs_chmod(const char *path, unsigned mode);
int vfs_chown(const char *path, struct identity owner);
int vfs_rename(const char *src, const char *dst);
int vfs_symlink(const char *target, const char *path);
int vfs_readlink(const char *path, char *out);
int vfs_mkdir(const char *path);
int vfs_remove(const char *path, int directory);
int vfs_cd(const char *path);
int vfs_chdir(struct files *files, const char *path);
int vfs_info(struct fs_info *out);
int vfs_pwd(void);
const char *vfs_prompt_path(void);
int vfs_list(const char *path, emit_fn emit);
void vfs_init_files(struct files *files);
void vfs_close_all(struct files *files);
int vfs_commit(struct files *files, int fd);
int vfs_open(struct files *files, const char *path, unsigned flags);
int vfs_close(struct files *files, int fd);
int vfs_read(struct files *files, int fd, void *dst, unsigned len);
int vfs_write(struct files *files, int fd, const void *src, unsigned len);
int vfs_command(char *line);
int vfs_store(const char *path, const void *data, unsigned len, int append);
