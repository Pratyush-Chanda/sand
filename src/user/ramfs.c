/* ramfs - in-memory writable filesystem. Clients send paths in granted pages and
 * receive data in pages they granted. Backed by a tree of in-memory nodes. */
#include "ulib.h"
#include "../abi.h"

#define WINDOW       0x60000000ULL   /* where granted pages get mapped into this task */
#define WINDOW_PAGES 8
#define MAX_NODES    256
#define MAX_HANDLES  128
#define PATH_MAX_LEN 200
#define MAX_DATA_BYTES (64 * 1024)   /* 64 KiB per file max */
#define TOTAL_QUOTA (4 * 1024 * 1024) /* 4 MiB total */
#define MAX_SLOTS (TOTAL_QUOTA / MAX_DATA_BYTES)   /* 64 fixed data slots */

enum { K_FILE = 1, K_DIR = 2 };

struct node {
    int used, kind;
    u32 mode;             /* permission bits */
    u32 mtime;            /* modification time (seconds since boot) */
    u64 size;             /* for files: data size; for dirs: 0 */
    u64 data_off;         /* offset into the global data pool (slot * MAX_DATA_BYTES) */
    int data_slot;        /* index into slot_used (-1 for directories) */
    char name[32];        /* name within parent (no '/') */
    int parent;           /* index of parent node */
    int first_child;      /* index of first child (linked list via sibling) */
    int next_sibling;     /* index of next sibling */
};

struct handle {
    int used;
    u64 owner;
    int kind;             /* K_FILE or K_DIR */
    int node_idx;         /* index into nodes[] */
    u64 offset;           /* current read/write offset for files */
};

static struct node nodes[MAX_NODES];
static struct handle handles[MAX_HANDLES];
static u8 data_pool[TOTAL_QUOTA];
static u8 slot_used[MAX_SLOTS];   /* one bit per fixed 64 KiB data slot */
static int nnodes;
static u32 boot_time;

static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* fill n bytes of d with v */
static inline void mem_set(void *d, u8 v, u64 n) {
    u8 *p = d;
    while (n--) *p++ = v;
}

/* current time in seconds since boot (coarse, from kernel clock) */
static u32 now(void) { return (u32)(sys_clock(1) / 1000000000ULL); }

/* find a free node slot */
static int node_alloc(int kind, int parent, const char *name, u32 mode) {
    if (nnodes >= MAX_NODES) return -1;
    for (int i = 0; i < MAX_NODES; i++) {
        if (!nodes[i].used) {
            nodes[i].used = 1;
            nodes[i].kind = kind;
            nodes[i].mode = mode;
            nodes[i].mtime = now();
            nodes[i].size = 0;
            nodes[i].data_slot = -1;
            nodes[i].parent = parent;
            /* files get a fixed 64 KiB slot so two files never share offsets;
             * slots never overlap and never fragment, so unlinking any file
             * cannot make a later allocation collide with a live file. */
            if (kind == K_FILE) {
                int slot = -1;
                for (int s = 0; s < MAX_SLOTS; s++) {
                    if (!slot_used[s]) { slot = s; break; }
                }
                if (slot < 0) {
                    nodes[i].used = 0;
                    return -1; /* no free data slots */
                }
                slot_used[slot] = 1;
                nodes[i].data_slot = slot;
                nodes[i].data_off = (u64)slot * MAX_DATA_BYTES;
            } else {
                nodes[i].data_off = 0;
            }
            nodes[i].first_child = -1;
            nodes[i].next_sibling = -1;
            u64 n = slen(name);
            if (n >= 32) n = 31;
            mem_copy(nodes[i].name, name, n);
            nodes[i].name[n] = 0;
            /* link into parent's child list */
            if (parent >= 0) {
                nodes[i].next_sibling = nodes[parent].first_child;
                nodes[parent].first_child = i;
            }
            nnodes++;
            return i;
        }
    }
    return -1;
}

/* free a node and its data (recursive for directories) */
static void node_free(int idx) {
    if (!nodes[idx].used) return;
    if (nodes[idx].kind == K_DIR) {
        int child = nodes[idx].first_child;
        while (child >= 0) {
            int next = nodes[child].next_sibling;
            node_free(child);
            child = next;
        }
    } else {
        /* file: release its fixed slot back to the pool */
        if (nodes[idx].data_slot >= 0)
            slot_used[nodes[idx].data_slot] = 0;
    }
    nodes[idx].used = 0;
    nnodes--;
}

/* lookup a child by name in a directory */
static int dir_find_child(int dir_idx, const char *name) {
    int child = nodes[dir_idx].first_child;
    while (child >= 0) {
        if (streq(nodes[child].name, name)) return child;
        child = nodes[child].next_sibling;
    }
    return -1;
}

/* resolve a path to a node index; returns -1 on not found, -2 on not a dir in path.
 * If parent_out and name_out are non-NULL, they are set to the parent directory index
 * and the final component name (whether found or not). */
static int path_resolve(const char *path, int *parent_out, char *name_out) {
    if (!path[0]) return 0;  /* root */
    int cur = 0;  /* root is always node 0 */
    char name[32];
    u64 i = 0, start = 0;
    while (path[i]) {
        if (path[i] == '/') {
            if (i > start) {
                u64 n = i - start;
                if (n >= 32) return -1;
                mem_copy(name, path + start, n);
                name[n] = 0;
                if (nodes[cur].kind != K_DIR) {
                    if (parent_out) *parent_out = cur;   /* parent is not a dir */
                    return -2;
                }
                int child = dir_find_child(cur, name);
                if (child < 0) {
                    /* missing intermediate component: the path does not resolve.
                     * Leave parent_out unset so callers that create (do_create,
                     * do_unlink, do_mkdir, ...) see parent < 0 and return -ENOENT
                     * instead of wrongly creating a node in an ancestor dir. */
                    return -1;
                }
                cur = child;
            }
            start = i + 1;
        }
        i++;
    }
    if (i > start) {
        u64 n = i - start;
        if (n >= 32) return -1;
        mem_copy(name, path + start, n);
        name[n] = 0;
        if (nodes[cur].kind != K_DIR) {
            if (parent_out) *parent_out = cur;   /* parent is not a dir */
            return -2;
        }
        int child = dir_find_child(cur, name);
        if (child < 0) {
            if (parent_out) { *parent_out = cur; mem_copy(name_out, name, n + 1); }
            return -1;
        }
        if (parent_out) { *parent_out = cur; mem_copy(name_out, name, n + 1); }
        return child;
    }
    if (parent_out) { *parent_out = -1; if (name_out) name_out[0] = 0; }
    return cur;
}

/* get path from client's granted page */
static int get_path(const struct msg *m, char *out) {
    if (!m->map_n || m->a > PATH_MAX_LEN) return -1;
    const char *p = (const char *)m->map_va;
    u64 n = m->a, i = 0, o = 0;
    while (i < n && p[i] == '/') i++;
    for (; i < n && p[i]; i++) out[o++] = p[i];
    while (o && out[o - 1] == '/') o--;
    out[o] = 0;
    if (o == 1 && out[0] == '.') out[0] = 0;
    return 0;
}

/* find a free handle slot */
static int handle_alloc(u64 owner, int kind, int node_idx) {
    for (int h = 0; h < MAX_HANDLES; h++) {
        if (!handles[h].used) {
            handles[h].used = 1;
            handles[h].owner = owner;
            handles[h].kind = kind;
            handles[h].node_idx = node_idx;
            handles[h].offset = 0;
            return h;
        }
    }
    return -1;
}

static struct handle *get_handle(u64 h, u64 owner) {
    if (h >= MAX_HANDLES || !handles[h].used || handles[h].owner != owner) return 0;
    return &handles[h];
}

/* ---- request handlers ------------------------------------------------------ */

static long do_open(const struct msg *m, u64 *extra) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    int idx = path_resolve(path, 0, 0);
    if (idx < 0) return VFS_ENOENT;
    int kind = nodes[idx].kind;
    int h = handle_alloc(m->from, kind, idx);
    if (h < 0) return VFS_ENOMEM;
    *extra = kind == K_FILE ? nodes[idx].size : 0;
    return h;
}

static long do_read(const struct msg *m) {
    struct handle *h = get_handle(m->a & 0xFFFF, m->from);
    u64 len = m->a >> 16, off = m->b;
    if (!h || h->kind != K_FILE) return VFS_EBADF;
    if (!m->map_n || len > m->map_n * 4096) return VFS_EINVAL;
    struct node *n = &nodes[h->node_idx];
    if (off >= n->size) return 0;
    if (len > n->size - off) len = n->size - off;
    mem_copy((void *)m->map_va, data_pool + n->data_off + off, len);
    return (long)len;
}

static long do_write(const struct msg *m) {
    struct handle *h = get_handle(m->a & 0xFFFF, m->from);
    u64 len = m->a >> 16, off = m->b;
    if (!h || h->kind != K_FILE) return VFS_EBADF;
    if (!m->map_n || len > m->map_n * 4096) return VFS_EINVAL;
    struct node *n = &nodes[h->node_idx];
    if (off > MAX_DATA_BYTES) return VFS_EINVAL;   /* guard against off+len wrap */
    if (off + len > MAX_DATA_BYTES) return VFS_EINVAL;
    /* the file's fixed slot was reserved at creation, so it always fits in the pool */
    if (off + len > n->size) {
        /* zero the newly extended region so holes read as zero */
        mem_set(data_pool + n->data_off + n->size, 0, (off + len) - n->size);
        n->size = off + len;
    }
    mem_copy(data_pool + n->data_off + off, (const void *)m->map_va, len);
    n->mtime = now();
    return (long)len;
}

static long do_stat(const struct msg *m, u64 *extra) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    int idx = path_resolve(path, 0, 0);
    if (idx < 0) return VFS_ENOENT;
    u32 mode = nodes[idx].mode;
    u32 mtime = nodes[idx].mtime;
    *extra = (u64)nodes[idx].kind | ((u64)mode << 8) | ((u64)mtime << 24);
    return nodes[idx].kind == K_FILE ? (long)nodes[idx].size : 0;
}

static long do_close(const struct msg *m) {
    struct handle *h = get_handle(m->a, m->from);
    if (h) { h->used = 0; return 0; }
    return VFS_EBADF;
}

static long do_readdir(const struct msg *m, u64 *extra) {
    struct handle *h = get_handle(m->a, m->from);
    if (!h || h->kind != K_DIR) return VFS_EBADF;
    if (!m->map_n) return VFS_EINVAL;
    int child = nodes[h->node_idx].first_child;
    for (u64 i = 0; i < m->b && child >= 0; i++) child = nodes[child].next_sibling;
    if (child < 0) return VFS_ENOENT;
    u64 n = slen(nodes[child].name);
    if (n > 4095) n = 4095;
    mem_copy((void *)m->map_va, nodes[child].name, n);
    ((char *)m->map_va)[n] = 0;
    *extra = nodes[child].kind;
    return 0;
}

/* create a new file (or truncate existing) */
static long do_create(const struct msg *m, u64 *extra) {
    char path[PATH_MAX_LEN + 1];
    u64 path_len = m->a & 0xFFFF;
    u32 mode = (m->a >> 16) & 07777;
    if (!m->map_n || path_len > PATH_MAX_LEN) return VFS_EINVAL;
    const char *p = (const char *)m->map_va;
    u64 i = 0, o = 0;
    while (i < path_len && p[i] == '/') i++;
    for (; i < path_len && p[i]; i++) path[o++] = p[i];
    while (o && path[o - 1] == '/') o--;
    path[o] = 0;
    if (o == 1 && path[0] == '.') path[0] = 0;
    if (!path[0]) return VFS_EINVAL;  /* can't create root */
    if (!mode) mode = 0644;
    char name[32];
    int parent_idx = -1;
    int r = path_resolve(path, &parent_idx, name);
    if (r >= 0) return VFS_EEXIST;       /* already exists */
    if (parent_idx < 0) return VFS_ENOENT; /* parent dir doesn't exist */
    if (nodes[parent_idx].kind != K_DIR) return VFS_ENOTDIR;
    int idx = node_alloc(K_FILE, parent_idx, name, mode);
    if (idx < 0) return VFS_ENOMEM;
    int h = handle_alloc(m->from, K_FILE, idx);
    if (h < 0) { node_free(idx); return VFS_ENOMEM; }
    *extra = 0;
    return h;
}

/* truncate a file to a given length */
static long do_truncate(const struct msg *m) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    if (!path[0]) return VFS_EINVAL;
    u64 len = m->b;
    if (len > MAX_DATA_BYTES) return VFS_EINVAL;
    int idx = path_resolve(path, 0, 0);
    if (idx < 0) return VFS_ENOENT;
    struct node *n = &nodes[idx];
    if (n->kind != K_FILE) return VFS_EISDIR;
    if (len > n->size)
        /* zero the newly extended region so holes read as zero */
        mem_set(data_pool + n->data_off + n->size, 0, len - n->size);
    n->size = len;
    n->mtime = now();
    return 0;
}

/* unlink (delete) a file */
static long do_unlink(const struct msg *m) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    if (!path[0]) return VFS_EINVAL;
    char name[32];
    int parent_idx = -1;
    int r = path_resolve(path, &parent_idx, name);
    if (parent_idx < 0) return VFS_ENOENT;
    if (nodes[parent_idx].kind != K_DIR) return VFS_ENOTDIR;
    int child = dir_find_child(parent_idx, name);
    if (child < 0) return VFS_ENOENT;
    if (nodes[child].kind != K_FILE) return VFS_EISDIR;
    /* unlink from parent's child list */
    int *prev = &nodes[parent_idx].first_child;
    int cur = *prev;
    while (cur >= 0) {
        if (cur == child) { *prev = nodes[cur].next_sibling; break; }
        prev = &nodes[cur].next_sibling;
        cur = *prev;
    }
    node_free(child);
    return 0;
}

/* rename a file or directory */
static long do_rename(const struct msg *m) {
    if (!m->map_n) return VFS_EINVAL;
    u64 old_len = m->a & 0xFFFF;
    u64 new_len = m->a >> 16;
    if (old_len > PATH_MAX_LEN || new_len > PATH_MAX_LEN) return VFS_ENAMETOOLONG;
    const char *p = (const char *)m->map_va;
    char old_path[PATH_MAX_LEN + 1], new_path[PATH_MAX_LEN + 1];
    u64 i;
    for (i = 0; i < old_len && p[i]; i++) old_path[i] = p[i];
    old_path[i] = 0;
    p += old_len + 1;  /* skip NUL */
    for (i = 0; i < new_len && p[i]; i++) new_path[i] = p[i];
    new_path[i] = 0;
    if (!old_path[0] || !new_path[0]) return VFS_EINVAL;
    char old_name[32], new_name[32];
    int old_parent_idx = -1;
    int r = path_resolve(old_path, &old_parent_idx, old_name);
    if (old_parent_idx < 0) return VFS_ENOENT;
    if (nodes[old_parent_idx].kind != K_DIR) return VFS_ENOTDIR;
    int child = dir_find_child(old_parent_idx, old_name);
    if (child < 0) return VFS_ENOENT;
    int new_parent_idx = -1;
    r = path_resolve(new_path, &new_parent_idx, new_name);
    if (r >= 0) return VFS_EEXIST;  /* target exists */
    if (new_parent_idx < 0) return VFS_ENOENT;   /* target parent doesn't exist */
    if (nodes[new_parent_idx].kind != K_DIR) return VFS_ENOTDIR;
    /* check for moving a dir into its own descendant */
    if (nodes[child].kind == K_DIR) {
        int cur = new_parent_idx;
        while (cur >= 0) {
            if (cur == child) return VFS_EINVAL;
            cur = nodes[cur].parent;
        }
    }
    /* unlink from old parent */
    int *prev = &nodes[old_parent_idx].first_child;
    int cur = *prev;
    while (cur >= 0) {
        if (cur == child) { *prev = nodes[cur].next_sibling; break; }
        prev = &nodes[cur].next_sibling;
        cur = *prev;
    }
    /* link into new parent */
    nodes[child].parent = new_parent_idx;
    nodes[child].next_sibling = nodes[new_parent_idx].first_child;
    nodes[new_parent_idx].first_child = child;
    /* update name */
    u64 n = slen(new_name);
    if (n >= 32) n = 31;
    mem_copy(nodes[child].name, new_name, n);
    nodes[child].name[n] = 0;
    nodes[child].mtime = now();
    return 0;
}

/* create a directory */
static long do_mkdir(const struct msg *m) {
    char path[PATH_MAX_LEN + 1];
    u64 path_len = m->a & 0xFFFF;
    u32 mode = (m->a >> 16) & 07777;
    if (!m->map_n || path_len > PATH_MAX_LEN) return VFS_EINVAL;
    const char *p = (const char *)m->map_va;
    u64 i = 0, o = 0;
    while (i < path_len && p[i] == '/') i++;
    for (; i < path_len && p[i]; i++) path[o++] = p[i];
    while (o && path[o - 1] == '/') o--;
    path[o] = 0;
    if (o == 1 && path[0] == '.') path[0] = 0;
    if (!path[0]) return VFS_EINVAL;
    if (!mode) mode = 0755;
    char name[32];
    int parent_idx = -1;
    int r = path_resolve(path, &parent_idx, name);
    if (r >= 0) return VFS_EEXIST;
    if (parent_idx < 0) return VFS_ENOENT;
    if (nodes[parent_idx].kind != K_DIR) return VFS_ENOTDIR;
    int idx = node_alloc(K_DIR, parent_idx, name, mode);
    if (idx < 0) return VFS_ENOMEM;
    return 0;
}

/* remove a directory (must be empty) */
static long do_rmdir(const struct msg *m) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    if (!path[0]) return VFS_EINVAL;
    char name[32];
    int parent_idx = -1;
    (void)path_resolve(path, &parent_idx, name);
    if (parent_idx < 0) return VFS_ENOENT;
    if (nodes[parent_idx].kind != K_DIR) return VFS_ENOTDIR;
    int child = dir_find_child(parent_idx, name);
    if (child < 0) return VFS_ENOENT;
    if (nodes[child].kind != K_DIR) return VFS_ENOTDIR;
    if (nodes[child].first_child >= 0) return VFS_ENOTEMPTY;
    int *prev = &nodes[parent_idx].first_child;
    int cur = *prev;
    while (cur >= 0) {
        if (cur == child) { *prev = nodes[cur].next_sibling; break; }
        prev = &nodes[cur].next_sibling;
        cur = *prev;
    }
    node_free(child);
    return 0;
}

void _start(void) {
    /* initialize root directory */
    boot_time = now();
    int root = node_alloc(K_DIR, -1, "", 0755);
    if (root != 0) sys_exit();  /* must be node 0 */
    /* directory names need no leading "/": node_alloc stores the name as given,
     * and path_resolve looks up children by bare name. */
    node_alloc(K_DIR, root, "tmp", 0755);
    node_alloc(K_DIR, root, "var", 0755);
    node_alloc(K_DIR, root, "home", 0755);
    node_alloc(K_DIR, root, "root", 0755);

    ns_register("ramfs");
    sys_watch();

    for (;;) {
        struct msg m;
        sys_recv_win(&m, WINDOW, WINDOW_PAGES);
        if (m.from == KERNEL_FROM) {
            if (m.tag == MSG_TASK_DIED)
                for (int h = 0; h < MAX_HANDLES; h++)
                    if (handles[h].used && handles[h].owner == m.a) handles[h].used = 0;
            continue;
        }
        long result = VFS_EINVAL;
        u64 extra = 0;
        switch (m.tag) {
        case VFS_OPEN:    result = do_open(&m, &extra); break;
        case VFS_READ:    result = do_read(&m); break;
        case VFS_WRITE:   result = do_write(&m); break;
        case VFS_STAT:    result = do_stat(&m, &extra); break;
        case VFS_CLOSE:   result = do_close(&m); break;
        case VFS_READDIR: result = do_readdir(&m, &extra); break;
        case VFS_CREATE:  result = do_create(&m, &extra); break;
        case VFS_TRUNCATE: result = do_truncate(&m); break;
        case VFS_UNLINK:  result = do_unlink(&m); break;
        case VFS_RENAME:  result = do_rename(&m); break;
        case VFS_MKDIR:   result = do_mkdir(&m); break;
        case VFS_RMDIR:   result = do_rmdir(&m); break;
        }
        if (m.map_n) sys_munmap(m.map_va, m.map_n);
        sys_send(m.from, MSG_REPLY, (u64)result, extra);
    }
}