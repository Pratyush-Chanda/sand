/* vfsc.h - client side of the VFS protocol. */
#ifndef VFSC_H
#define VFSC_H
#include "ulib.h"

static inline char *vfs_scratch(void) {          /* one reusable page for outgoing paths */
    static char *page;
    if (!page) {
        long r = sys_mmap(0, 1, PROT_WRITE);
        page = r == -1 ? 0 : (char *)r;
    }
    return page;
}

static inline long vfs_path_call(u64 vfs, u64 tag, const char *path, u64 *extra) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n = 0;
    while (path[n] && n < 200) { p[n] = path[n]; n++; }
    p[n] = 0;
    struct msg m;
    if (sys_send_pages(vfs, tag, n, 0, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    if (extra) *extra = m.b;
    return (long)m.a;
}

static inline long vfs_open(u64 vfs, const char *path, u64 *size) {
    return vfs_path_call(vfs, VFS_OPEN, path, size);
}
static inline long vfs_stat(u64 vfs, const char *path, u64 *type) {
    return vfs_path_call(vfs, VFS_STAT, path, type);
}

/* read into `buf`, which must be page-aligned memory from sys_mmap(PROT_WRITE) */
static inline long vfs_read(u64 vfs, u64 h, u64 off, void *buf, u64 len) {
    struct msg m;
    u64 pages = (len + 4095) / 4096;
    if (sys_send_pages(vfs, VFS_READ, h | (len << 16), off, (u64)buf, pages, 1) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* the index-th entry of directory handle h; the name lands at the start of `page` */
static inline long vfs_readdir(u64 vfs, u64 h, u64 idx, void *page, u64 *type) {
    struct msg m;
    if (sys_send_pages(vfs, VFS_READDIR, h, idx, (u64)page, 1, 1) < 0) return -1;
    sys_recv_from(&m, vfs);
    if (type) *type = m.b;
    return (long)m.a;
}

static inline long vfs_close(u64 vfs, u64 h) {
    struct msg m;
    if (sys_send(vfs, VFS_CLOSE, h, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* create a new file (or truncate existing); mode is permissions (e.g. 0644) */
static inline long vfs_create(u64 vfs, const char *path, u32 mode) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n = 0;
    while (path[n] && n < 200) { p[n] = path[n]; n++; }
    p[n] = 0;
    struct msg m;
    if (sys_send_pages(vfs, VFS_CREATE, n | ((u64)mode << 16), 0, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* write to an open file handle; buf must be page-aligned from sys_mmap(PROT_WRITE) */
static inline long vfs_write(u64 vfs, u64 h, u64 off, void *buf, u64 len) {
    struct msg m;
    u64 pages = (len + 4095) / 4096;
    if (sys_send_pages(vfs, VFS_WRITE, h | (len << 16), off, (u64)buf, pages, 1) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* truncate a file to the given length */
static inline long vfs_truncate(u64 vfs, const char *path, u64 len) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n = 0;
    while (path[n] && n < 200) { p[n] = path[n]; n++; }
    p[n] = 0;
    struct msg m;
    if (sys_send_pages(vfs, VFS_TRUNCATE, n, len, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* unlink (delete) a file */
static inline long vfs_unlink(u64 vfs, const char *path) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n = 0;
    while (path[n] && n < 200) { p[n] = path[n]; n++; }
    p[n] = 0;
    struct msg m;
    if (sys_send_pages(vfs, VFS_UNLINK, n, 0, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* rename a file or directory; both paths in one granted page: old\0new */
static inline long vfs_rename(u64 vfs, const char *oldpath, const char *newpath) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n1 = 0;
    while (oldpath[n1] && n1 < 200) { p[n1] = oldpath[n1]; n1++; }
    p[n1] = 0;
    u64 n2 = 0;
    while (newpath[n2] && n1 + 1 + n2 < 200) { p[n1 + 1 + n2] = newpath[n2]; n2++; }
    p[n1 + 1 + n2] = 0;
    struct msg m;
    if (sys_send_pages(vfs, VFS_RENAME, n1 | (n2 << 16), 0, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* create a directory */
static inline long vfs_mkdir(u64 vfs, const char *path, u32 mode) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n = 0;
    while (path[n] && n < 200) { p[n] = path[n]; n++; }
    p[n] = 0;
    struct msg m;
    if (sys_send_pages(vfs, VFS_MKDIR, n | ((u64)mode << 16), 0, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}

/* remove a directory (must be empty) */
static inline long vfs_rmdir(u64 vfs, const char *path) {
    char *p = vfs_scratch();
    if (!p) return VFS_ENOMEM;
    u64 n = 0;
    while (path[n] && n < 200) { p[n] = path[n]; n++; }
    p[n] = 0;
    struct msg m;
    if (sys_send_pages(vfs, VFS_RMDIR, n, 0, (u64)p, 1, 0) < 0) return -1;
    sys_recv_from(&m, vfs);
    return (long)m.a;
}
#endif
