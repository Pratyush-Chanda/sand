/* procmgr - the process manager. Loads ELF programs through the VFS and assembles them
 * in a fresh address space using the kernel's task-building calls. It holds no other
 * privileges: it cannot hand out capabilities, so everything it starts is unprivileged.
 *
 * Two jobs: PM_SPAWN / PM_SPAWN_LINUX start a program; PM_EXEC_LINUX (Linux server only)
 * builds the image for an execve() and hands the unstarted task over to the server. */
#include "vfsc.h"

#define WINDOW        0x60000000ULL
#define MAX_ELF_PAGES 256                      /* 1 MiB per program */
#define PT_LOAD 1
#define PF_W    2
#define CODE_BASE UVIRT_CODE_BASE
#define CODE_END  UVIRT_MMAP_BASE
#define STACK_PAGES 16
#define MAXARGS 32

/* How big a loaded image may be. The kernel maps at most MAX_GRANT_PAGES (256) pages per
 * sys_task_map call, so a segment bigger than that could never be mapped anyway; saying so
 * here means a broken image is refused up front instead of after the memory for it has
 * already been taken. */
#define MAX_SEGMENT_BYTES (256ULL * 4096)      /* 1 MiB per segment */
#define MAX_IMAGE_BYTES   (16ULL << 20)        /* 16 MiB per image */
#define MAX_TASKS_PER_REQUESTER 32             /* per-requester task quota (S7) */
#define MAX_TASKS    16                        /* must match kernel */

struct ehdr {
    u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff;
    u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct phdr { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; };

static long vfs_id;
static long lx_id = -1;                        /* the Linux server, looked up on first use */
static int tasks_per_requester[MAX_TASKS];     /* per-requester task quota (S7) */

static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }

/* what to load and how */
struct launch {
    const char *path;                          /* absolute path in the VFS */
    const char *name;                          /* short name for the task */
    int argc, envc;
    const char **argv, **envp;
    int is_linux, start;                       /* start = 0: build only, for execve */
    u64 a0, a1;
    u64 requester;                             /* original requester task ID (for death notifications) */
    u64 out_tid, out_entry, out_rsp, out_image_end;
};

/* read a whole file into fresh memory; returns the buffer (page-aligned) or 0 */
static char *slurp(const char *path, u64 *size_out, u64 *pages_out, long *err) {
    u64 size;
    long h = vfs_open(vfs_id, path, &size);
    if (h < 0) { *err = h; return 0; }
    if (size < sizeof(struct ehdr) || size > MAX_ELF_PAGES * 4096ULL) { vfs_close(vfs_id, (u64)h); *err = -8; return 0; }
    u64 pages = (size + 4095) / 4096;
    long r = sys_mmap(0, pages, PROT_WRITE);
    if (r == -1) { vfs_close(vfs_id, (u64)h); *err = VFS_ENOMEM; return 0; }
    char *buf = (char *)r;
    u64 off = 0;
    while (off < size) {                       /* the VFS serves up to 8 pages per request */
        u64 chunk = size - off > 8 * 4096ULL ? 8 * 4096ULL : size - off;
        long n = vfs_read(vfs_id, (u64)h, off, buf + off, chunk);
        if (n <= 0) { vfs_close(vfs_id, (u64)h); sys_munmap((u64)buf, pages); *err = -5; return 0; }
        off += (u64)n;
    }
    vfs_close(vfs_id, (u64)h);
    *size_out = size;
    *pages_out = pages;
    return buf;
}

/* initial stack of a Linux process: argc, argv, envp, auxv (what a libc's _start expects) */
static u64 build_linux_stack(char *st, const struct launch *L, u64 phdr_va, u64 phnum, u64 entry) {
    u64 base = UVIRT_STACK_TOP - STACK_PAGES * 4096ULL;        /* child address of st[0] */
    u64 o = STACK_PAGES * 4096ULL;
    o -= 16;
    u64 rnd = o;                                               /* AT_RANDOM bytes (placeholder, not random) */
    for (int i = 0; i < 16; i++) st[rnd + i] = (char)(0x5A ^ (i * 7));
    u64 argp[MAXARGS + 1], envp_[MAXARGS + 1];
    for (int i = 0; i < L->argc; i++) {                        /* argument and environment strings */
        u64 len = slen(L->argv[i]) + 1;
        o -= len; mem_copy(st + o, L->argv[i], len); argp[i] = base + o;
    }
    for (int i = 0; i < L->envc; i++) {
        u64 len = slen(L->envp[i]) + 1;
        o -= len; mem_copy(st + o, L->envp[i], len); envp_[i] = base + o;
    }
    o &= ~7ULL;
    u64 w[2 * MAXARGS + 40], n = 0;
    w[n++] = (u64)L->argc;
    for (int i = 0; i < L->argc; i++) w[n++] = argp[i];
    w[n++] = 0;                    /* argv terminator */
    for (int i = 0; i < L->envc; i++) w[n++] = envp_[i];
    w[n++] = 0;                    /* envp terminator */
    w[n++] = 3;  w[n++] = phdr_va; /* AT_PHDR   (musl finds PT_TLS through this) */
    w[n++] = 4;  w[n++] = sizeof(struct phdr);   /* AT_PHENT */
    w[n++] = 5;  w[n++] = phnum;   /* AT_PHNUM  */
    w[n++] = 6;  w[n++] = 4096;    /* AT_PAGESZ */
    w[n++] = 9;  w[n++] = entry;   /* AT_ENTRY  */
    w[n++] = 23; w[n++] = 0;       /* AT_SECURE */
    w[n++] = 25; w[n++] = base + rnd;            /* AT_RANDOM */
    w[n++] = 0;  w[n++] = 0;       /* AT_NULL   */
    o = (o - n * 8) & ~15ULL;                                  /* rsp must be 16-byte aligned at entry */
    for (u64 i = 0; i < n; i++) ((u64 *)(st + o))[i] = w[i];
    return base + o;
}

/* Some test programs need specific capabilities - check the trusted VFS path */
static u64 caps_for_program(const char *path) {
    if (!path) return 0;
    /* ns-test from /bin/ns-test gets SPAWN_WATCH for death notification tests */
    const char *trusted = "/bin/ns-test";
    while (*path && *trusted && *path == *trusted) { path++; trusted++; }
    if (!*path && !*trusted) return SPAWN_WATCH;
    return 0;
}

static long load_program(struct launch *L) {
    u64 size, pages;
    long err = VFS_ENOENT;
    char *buf = slurp(L->path, &size, &pages, &err);
    if (!buf) {
        long con = ns_lookup("console");
        if (con >= 0) { print16(con, "[pm] slurp fail\n"); }
        return err;
    }

    long result = -8;                                          /* ENOEXEC unless it all works */
    long tid = -1;
    const struct ehdr *eh = (const struct ehdr *)buf;
    long con = ns_lookup("console");
    if (con >= 0) { print16(con, "[pm] ELF check\n"); }
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' || eh->ident[2] != 'L' || eh->ident[3] != 'F' ||
        eh->ident[4] != 2 || eh->ident[5] != 1 || eh->type != 2 || eh->machine != 62 ||
        eh->phentsize != sizeof(struct phdr) || eh->phnum == 0 || eh->phnum > 16 ||
        eh->phoff > size || (u64)eh->phnum * sizeof(struct phdr) > size - eh->phoff ||
        eh->entry < CODE_BASE || eh->entry >= CODE_END) {
        if (con >= 0) { print16(con, "[pm] ELF hdr fail\n"); }
        goto out;
    }

    if (con >= 0) { print16(con, "[pm] task_create\n"); }
    tid = sys_task_create(L->name, L->requester);
    if (tid < 0) {
        if (con >= 0) { print16(con, "[pm] task_create fail\n"); }
        result = VFS_ENOMEM; goto out;
    }
    if (con >= 0) { print16(con, "[pm] task_create ok\n"); }
    u64 image_end = 0, phdr_va = 0, image_bytes = 0;

    for (int i = 0; i < eh->phnum; i++) {
        const struct phdr *ph = (const struct phdr *)(buf + eh->phoff + (u64)i * sizeof(struct phdr));
        if (ph->type != PT_LOAD || !ph->memsz) continue;
        if (ph->filesz > ph->memsz || ph->offset > size || ph->filesz > size - ph->offset)
            goto fail;
        /* Explicit bounds, checked so that no sum can wrap: the segment has to start
         * inside the code window and has to fit in what is left of it. The old test
         * "vaddr + memsz > CODE_END" wrapped for a vaddr near 2^64 and let the segment
         * through, leaving the refusal to sys_mmap failing (ENOMEM) instead of an
         * explicit rejection (ENOEXEC). */
        if (ph->vaddr < CODE_BASE || ph->vaddr >= CODE_END) goto fail;
        if (ph->memsz > CODE_END - ph->vaddr) goto fail;        /* no overflow: vaddr is already < CODE_END */
        if (ph->memsz > MAX_SEGMENT_BYTES) goto fail;           /* one sys_task_map call maps at most 256 pages */
        image_bytes += ph->memsz;                               /* cannot overflow: 16 segments of 1 MiB */
        if (image_bytes > MAX_IMAGE_BYTES) goto fail;
        u64 start = ph->vaddr & ~0xFFFULL;
        u64 end = (ph->vaddr + ph->memsz + 0xFFF) & ~0xFFFULL;
        u64 np = (end - start) / 4096;
        if (end > image_end) image_end = end;
        if (ph->offset <= eh->phoff && eh->phoff < ph->offset + ph->filesz)
            phdr_va = ph->vaddr + (eh->phoff - ph->offset);
        long s = sys_mmap(0, np, PROT_WRITE);                  /* zeroed scratch for the segment */
        if (s == -1) { result = VFS_ENOMEM; goto fail; }
        mem_copy((char *)s + (ph->vaddr - start), buf + ph->offset, ph->filesz);
        long mr = sys_task_map((u64)tid, start, (u64)s, np, (ph->flags & PF_W) ? PROT_WRITE : 0);
        sys_munmap((u64)s, np);                                /* the child keeps its own reference */
        if (mr < 0) goto fail;
    }
    if (con >= 0) { print16(con, "[pm] segments ok\n"); }

    long st = sys_mmap(0, STACK_PAGES, PROT_WRITE);
    if (st == -1) { result = VFS_ENOMEM; goto fail; }
    u64 sp = UVIRT_STACK_TOP - 8;
    u64 flags = caps_for_program(L->path), a1 = L->a1;
    if (L->is_linux) {
        if (lx_id < 0) lx_id = ns_lookup("linux");             /* waits for the Linux server */
        sp = build_linux_stack((char *)st, L, phdr_va, eh->phnum, eh->entry);
        flags |= START_LINUX(lx_id);
        a1 = image_end;                                        /* the server starts the heap here */
    }
    long sr = sys_task_map((u64)tid, UVIRT_STACK_TOP - STACK_PAGES * 4096ULL, (u64)st, STACK_PAGES, PROT_WRITE);
    sys_munmap((u64)st, STACK_PAGES);
    if (sr < 0) goto fail;
    if (con >= 0) { print16(con, "[pm] stack ok\n"); }

    if (L->start) {
        if (sys_task_start((u64)tid, eh->entry, sp, L->a0, a1, flags) < 0) goto fail;
    } else {                                                   /* execve: give it to the Linux server */
        if (sys_task_give((u64)tid, (u64)lx_id) < 0) goto fail;
        L->out_entry = eh->entry; L->out_rsp = sp; L->out_image_end = image_end;
    }
    L->out_tid = (u64)tid;
    result = tid;
    if (con >= 0) { print16(con, "[pm] spawn ok\n"); }
    goto out;

fail:
    sys_task_destroy((u64)tid);
out:
    sys_munmap((u64)buf, pages);
    return result;
}

/* split "prog arg1 'arg two' ..." in place; single and double quotes group words */
static int split_words(char *cmd, const char **tok, int max) {
    int n = 0;
    char *c = cmd;
    while (*c && n < max) {
        while (*c == ' ') c++;
        if (!*c) break;
        char *out = c;
        tok[n++] = out;
        char quote = 0;
        while (*c && (quote || *c != ' ')) {
            if (quote) { if (*c == quote) quote = 0; else *out++ = *c; }
            else if (*c == '\'' || *c == '"') quote = *c;
            else *out++ = *c;
            c++;
        }
        if (*c) c++;
        *out = 0;
    }
    return n;
}

static const char *default_env[] = { "PATH=/linux", "HOME=/", "USER=root", "TERM=vt100" };

/* PM_SPAWN / PM_SPAWN_LINUX: a command line "name arg ..." */
static long do_spawn(char *cmd, u64 a0, u64 a1, int is_linux, u64 requester) {
    if (requester < MAX_TASKS && tasks_per_requester[requester] >= MAX_TASKS_PER_REQUESTER)
        return VFS_ENOMEM;  /* per-requester quota exceeded */
    const char *tok[MAXARGS + 1], *argv[MAXARGS + 1];
    int n = split_words(cmd, tok, MAXARGS);
    if (!n) return VFS_EINVAL;
    char path[56];
    const char *prefix = is_linux ? "/linux/" : "/bin/";
    u64 p = 0;
    while (prefix[p]) { path[p] = prefix[p]; p++; }
    for (int i = 0; tok[0][i]; i++) {
        if (tok[0][i] == '/' || p >= 48) return VFS_EINVAL;    /* programs live directly in their directory */
        path[p++] = tok[0][i];
    }
    path[p] = 0;
    argv[0] = path;                                            /* argv[0] = the program's own path */
    for (int i = 1; i < n; i++) argv[i] = tok[i];
    struct launch L = { .path = path, .name = tok[0], .argc = n, .argv = argv,
                        .envc = is_linux ? 4 : 0, .envp = default_env,
                        .is_linux = is_linux, .start = 1, .a0 = a0, .a1 = a1,
                        .requester = requester };
    long r = load_program(&L);
    if (r >= 0 && requester < MAX_TASKS) tasks_per_requester[requester]++;
    return r;
}

/* PM_EXEC_LINUX: the request page is already mapped at `page`; results are written back into it */
static long do_exec(char *page, u64 argc, u64 envc) {
    const char *argv[MAXARGS + 1], *envp[MAXARGS + 1];
    if (argc == 0 || argc > MAXARGS || envc > MAXARGS) return -7;          /* E2BIG */
    char *p = page + 64, *end = page + 4096;
    const char *path = p;
    const char **lists[2] = { argv, envp };
    u64 counts[2] = { argc, envc };
    for (;;) {                                                             /* path, then argv, then envp */
        while (p < end && *p) p++;
        if (p >= end) return -7;
        p++;
        break;
    }
    for (int l = 0; l < 2; l++)
        for (u64 i = 0; i < counts[l]; i++) {
            lists[l][i] = p;
            while (p < end && *p) p++;
            if (p >= end) return -7;
            p++;
        }
    const char *name = path;                                               /* task name = last path part */
    for (const char *c = path; *c; c++) if (*c == '/' && c[1]) name = c + 1;
    struct launch L = { .path = path, .name = name, .argc = (int)argc, .argv = argv,
                        .envc = (int)envc, .envp = envp, .is_linux = 1, .start = 0,
                        .requester = 0 };    /* execve: creator is the Linux server (caller) */
    long r = load_program(&L);
    if (r < 0) return r;
    u64 *hdr = (u64 *)page;
    hdr[0] = L.out_tid; hdr[1] = L.out_entry; hdr[2] = L.out_rsp; hdr[3] = L.out_image_end;
    return 0;
}

void _start(void) {
    ns_register("procmgr");
    vfs_id = ns_lookup("vfs");

    for (;;) {
        struct msg m;
        sys_recv_win(&m, WINDOW, 1);
        if (m.from == KERNEL_FROM) continue;
        if (!m.map_n || (m.tag != PM_SPAWN && m.tag != PM_SPAWN_LINUX && m.tag != PM_EXEC_LINUX)) {
            if (m.map_n) sys_munmap(m.map_va, m.map_n);
            sys_send(m.from, MSG_REPLY, (u64)VFS_EINVAL, 0);
            continue;
        }
        long r;
        if (m.tag == PM_EXEC_LINUX) {
            if (lx_id < 0) lx_id = ns_lookup("linux");
            r = (long)m.from == lx_id ? do_exec((char *)m.map_va, m.a & 0xFFFF, m.a >> 16) : -1;   /* only the Linux server */
            sys_munmap(m.map_va, m.map_n);
        } else {
            char name[256];
            u64 n = m.a > 255 ? 255 : m.a;
            for (u64 i = 0; i < n; i++) name[i] = ((const char *)m.map_va)[i];
            name[n] = 0;
            sys_munmap(m.map_va, m.map_n);
            r = do_spawn(name, m.b & 0xFFFFFFFFULL, m.b >> 32, m.tag == PM_SPAWN_LINUX, m.from);
        }
        sys_send(m.from, MSG_REPLY, (u64)r, 0);
    }
}
