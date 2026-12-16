/* vfs - userspace file server. Read-only, backed by the initrd (a ustar archive).
 * Clients send paths in granted pages and receive file data in pages they granted. */
#include "ulib.h"

#define WINDOW       0x60000000ULL   /* where granted pages get mapped into this task */
#define WINDOW_PAGES 8
#define MAX_FILES    128
#define MAX_HANDLES  64
#define MAX_HANDLES_PER_CLIENT 64    /* per-client handle quota (S3) */
#define MAX_TASKS    16              /* must match kernel */
#define PATH_MAX_LEN 200

struct file { const char *name; const u8 *data; u64 size; u32 mode; u32 mtime; };
static struct file files[MAX_FILES];
static int nfiles;

struct handle { int used; u64 owner; int kind; int idx; char dir[PATH_MAX_LEN + 1]; };
static struct handle handles[MAX_HANDLES];
static int handles_per_client[MAX_TASKS];  /* count of handles per client (by task id) */

/* ---- tar parsing ---------------------------------------------------------- */
static u64 octal(const char *s, int n) {
    u64 v = 0;
    for (int i = 0; i < n && s[i] >= '0' && s[i] <= '7'; i++) v = v * 8 + (u64)(s[i] - '0');
    return v;
}

static void parse_tar(const u8 *base, u64 size) {
    u64 off = 0;
    while (off + 512 <= size && nfiles < MAX_FILES) {
        const char *h = (const char *)base + off;
        if (!h[0]) break;
        u64 sz = octal(h + 124, 12);
        char type = h[156];
        if (off + 512 + sz > size) break;
        if (type == '0' || type == 0) {
            files[nfiles].name = h;
            files[nfiles].data = base + off + 512;
            files[nfiles].size = sz;
            files[nfiles].mode = (u32)octal(h + 100, 8) & 07777;     /* permission bits from the tar header */
            files[nfiles].mtime = (u32)octal(h + 136, 12);           /* modification time (seconds since 1970) */
            nfiles++;
        }
        off += 512 + ((sz + 511) & ~511ULL);
    }
}

/* ---- paths -------------------------------------------------------------------- */
static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int has_prefix(const char *s, const char *prefix, u64 plen) {
    for (u64 i = 0; i < plen; i++) if (s[i] != prefix[i]) return 0;
    return 1;
}

/* copy the request path out of the window, normalised: no leading/trailing '/', "." = root */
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

/* returns VFS_FILE (index in *idx), VFS_DIR, or 0 if it does not exist */
static int lookup(const char *path, int *idx) {
    if (!path[0]) return VFS_DIR;
    u64 plen = slen(path);
    for (int i = 0; i < nfiles; i++)
        if (streq(files[i].name, path)) { *idx = i; return VFS_FILE; }
    for (int i = 0; i < nfiles; i++)
        if (has_prefix(files[i].name, path, plen) && files[i].name[plen] == '/') return VFS_DIR;
    return 0;
}

/* the idx-th distinct entry directly inside directory `dir` */
static int dir_entry(const char *dir, u64 want, char *name, int *type) {
    u64 dlen = slen(dir), count = 0;
    for (int i = 0; i < nfiles; i++) {
        const char *rest = files[i].name;
        if (dlen) {
            if (!has_prefix(rest, dir, dlen) || rest[dlen] != '/') continue;
            rest += dlen + 1;
        }
        u64 clen = 0;
        while (rest[clen] && rest[clen] != '/') clen++;
        int seen = 0;                                /* skip names already produced */
        for (int j = 0; j < i && !seen; j++) {
            const char *r2 = files[j].name;
            if (dlen) {
                if (!has_prefix(r2, dir, dlen) || r2[dlen] != '/') continue;
                r2 += dlen + 1;
            }
            u64 c2 = 0;
            while (r2[c2] && r2[c2] != '/') c2++;
            if (c2 == clen && has_prefix(r2, rest, clen)) seen = 1;
        }
        if (seen) continue;
        if (count == want) {
            for (u64 k = 0; k < clen; k++) name[k] = rest[k];
            name[clen] = 0;
            *type = rest[clen] == '/' ? VFS_DIR : VFS_FILE;
            return 0;
        }
        count++;
    }
    return VFS_ENOENT;
}

/* ---- request handling --------------------------------------------------------- */
static long do_open(const struct msg *m, u64 *extra) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    int idx = -1, kind = lookup(path, &idx);
    long con = ns_lookup("console");
    if (con >= 0) {
        char buf[48];
        int len = 0;
        buf[len++] = '['; buf[len++] = 'v'; buf[len++] = 'f'; buf[len++] = 's'; buf[len++] = ']'; buf[len++] = ' ';
        buf[len++] = path[0]; buf[len++] = path[1]; buf[len++] = path[2]; buf[len++] = path[3];
        buf[len++] = ' '; buf[len++] = 'k'; buf[len++] = '='; buf[len++] = '0' + kind;
        buf[len++] = '\n'; buf[len] = 0;
        print16(con, buf);
    }
    if (!kind) return VFS_ENOENT;
    if (m->from < MAX_TASKS && handles_per_client[m->from] >= MAX_HANDLES_PER_CLIENT)
        return VFS_ENOMEM;  /* per-client quota exceeded */
    for (int h = 0; h < MAX_HANDLES; h++) {
        if (handles[h].used) continue;
        handles[h].used = 1;
        handles[h].owner = m->from;
        handles[h].kind = kind;
        handles[h].idx = idx;
        mem_copy(handles[h].dir, path, slen(path) + 1);
        *extra = kind == VFS_FILE ? files[idx].size : 0;
        if (m->from < MAX_TASKS) handles_per_client[m->from]++;
        return h;
    }
    return VFS_ENOMEM;
}

static struct handle *get_handle(u64 h, u64 owner) {
    if (h >= MAX_HANDLES || !handles[h].used || handles[h].owner != owner) return 0;
    return &handles[h];
}

static long do_read(const struct msg *m) {
    struct handle *h = get_handle(m->a & 0xFFFF, m->from);
    u64 len = m->a >> 16, off = m->b;
    if (!h || h->kind != VFS_FILE) return VFS_EBADF;
    if (!m->map_n || len > m->map_n * 4096) return VFS_EINVAL;
    const struct file *f = &files[h->idx];
    if (off >= f->size) return 0;
    if (len > f->size - off) len = f->size - off;
    mem_copy((void *)m->map_va, f->data + off, len);
    return (long)len;
}

static long do_stat(const struct msg *m, u64 *extra) {
    char path[PATH_MAX_LEN + 1];
    if (get_path(m, path) < 0) return VFS_EINVAL;
    int idx = -1, kind = lookup(path, &idx);
    if (!kind) return VFS_ENOENT;
    u32 mode = kind == VFS_FILE ? files[idx].mode : 0755;        /* directories are implied: rwxr-xr-x */
    u32 mtime = kind == VFS_FILE ? files[idx].mtime : 0;         /* directories are implied: no time of their own */
    *extra = (u64)kind | ((u64)mode << 8) | ((u64)mtime << 24);  /* type | mode<<8 | mtime<<24 */
    return kind == VFS_FILE ? (long)files[idx].size : 0;
}

static long do_readdir(const struct msg *m, u64 *extra) {
    struct handle *h = get_handle(m->a, m->from);
    if (!h || h->kind != VFS_DIR) return VFS_EBADF;
    if (!m->map_n) return VFS_EINVAL;
    int type = 0;
    long r = dir_entry(h->dir, m->b, (char *)m->map_va, &type);
    *extra = (u64)type;
    return r;
}

void _start(void) {
    u64 size;
    long base = sys_initrd_map(&size);
    if (base == -1) sys_exit();                      /* not privileged: nothing to serve */
    parse_tar((const u8 *)base, size);
    long con = ns_lookup("console");
    if (con >= 0) {
        char buf[32];
        int len = 0;
        const char *msg = "[vfs] parsed ";
        while (msg[len]) buf[len++] = msg[len];
        int n = nfiles;
        char digits[16];
        int d = 0;
        if (n == 0) digits[d++] = '0';
        while (n > 0) { digits[d++] = '0' + (n % 10); n /= 10; }
        while (d--) buf[len++] = digits[d];
        buf[len++] = ' files\n';
        buf[len] = 0;
        print16(con, buf);
    }
    ns_register("vfs");
    sys_watch();                                     /* hear about clients that die */

    for (;;) {
        struct msg m;
        sys_recv_win(&m, WINDOW, WINDOW_PAGES);
        if (m.from == KERNEL_FROM) {                 /* kernel notice: close the dead task's files */
            if (m.tag == MSG_TASK_DIED) {
                for (int h = 0; h < MAX_HANDLES; h++)
                    if (handles[h].used && handles[h].owner == m.a) {
                        handles[h].used = 0;
                        if (m.a < MAX_TASKS && handles_per_client[m.a] > 0)
                            handles_per_client[m.a]--;
                    }
            }
            continue;
        }
        long result = VFS_EINVAL;
        u64 extra = 0;
        switch (m.tag) {
        case VFS_OPEN:    result = do_open(&m, &extra); break;
        case VFS_READ:    result = do_read(&m); break;
        case VFS_STAT:    result = do_stat(&m, &extra); break;
        case VFS_READDIR: result = do_readdir(&m, &extra); break;
        case VFS_CLOSE: {
            struct handle *h = get_handle(m.a, m.from);
            if (h) { h->used = 0; result = 0;
                if (m.from < MAX_TASKS && handles_per_client[m.from] > 0)
                    handles_per_client[m.from]--;
            } else result = VFS_EBADF;
            break;
        }
        }
        if (m.map_n) sys_munmap(m.map_va, m.map_n);  /* release the client's pages first */
        sys_send(m.from, MSG_REPLY, (u64)result, extra);
    }
}
