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
#endif
