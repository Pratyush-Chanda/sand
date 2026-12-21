/* fs-test - exercises the ramfs: create, write, read, truncate, unlink, rename, mkdir, rmdir. */
#include "vfsc.h"

static u64 console;
static char *page;
static u64 pos;

static void begin(void) { page = (char *)sys_mmap(0, 1, PROT_WRITE); pos = 0; }
static void add(const char *s) { while (*s && pos < 4095) page[pos++] = *s++; }
static void add_num(long v) {
    char tmp[24], *p = tmp;
    if (v < 0) { add("-"); v = -v; }
    p = put_u64(p, (u64)v);
    *p = 0;
    add(tmp);
}
static void flush(void) {
    sys_send_pages(console, MSG_PRINT_PAGE, pos, 0, (u64)page, 1, 0);
    sys_munmap((u64)page, 1);
}
static void check_ok(const char *what, long r) {
    begin();
    add("[fs] "); add(what); add(" = "); add_num(r);
    if (r < 0) { add("  FAIL"); }
    else { add("  ok"); }
    add("\n");
    flush();
}
static void check_eq(const char *what, long r, long expected) {
    begin();
    add("[fs] "); add(what); add(" = "); add_num(r);
    if (r != expected) { add("  EXPECTED "); add_num(expected); add("  FAIL"); }
    else { add("  ok"); }
    add("\n");
    flush();
}

static void test_basic(u64 ramfs) {
    u64 size;
    long h = vfs_open(ramfs, "/nonexist", &size);
    check_eq("open missing", h, VFS_ENOENT);

    long c = vfs_create(ramfs, "/testfile", 0644);
    check_ok("create file", c);
    if (c < 0) return;
    h = c;
    const char *data = "hello world\n";
    u64 len = 12;
    char *wbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    mem_copy(wbuf, data, len);
    long w = vfs_write(ramfs, h, 0, wbuf, len);
    sys_munmap((u64)wbuf, 1);
    check_eq("write", w, (long)len);
    vfs_close(ramfs, h);

    h = vfs_open(ramfs, "/testfile", &size);
    check_ok("open file", h);
    if (h < 0) return;
    char *buf = (char *)sys_mmap(0, 1, PROT_WRITE);
    long n = vfs_read(ramfs, h, 0, buf, 64);
    check_eq("read", n, (long)len);
    if (n == 12) {
        begin(); add("[fs] content: "); add(buf); add(" ok\n"); flush();
    }
    sys_munmap((u64)buf, 1);
    vfs_close(ramfs, h);

    /* test truncate */
    long t = vfs_truncate(ramfs, "/testfile", 5);
    check_eq("truncate to 5", t, 0);
    h = vfs_open(ramfs, "/testfile", &size);
    check_ok("open after truncate", h);
    if (h >= 0) {
        buf = (char *)sys_mmap(0, 1, PROT_WRITE);
        n = vfs_read(ramfs, h, 0, buf, 64);
        check_eq("read after truncate", n, 5);
        if (n == 5) {
            begin(); add("[fs] truncated content: "); add(buf); add(" ok\n"); flush();
        }
        sys_munmap((u64)buf, 1);
        vfs_close(ramfs, h);
    }

    /* test unlink */
    long u = vfs_unlink(ramfs, "/testfile");
    check_eq("unlink", u, 0);
    h = vfs_open(ramfs, "/testfile", &size);
    check_eq("open after unlink", h, VFS_ENOENT);
}

static void test_rename(u64 ramfs) {
    long c = vfs_create(ramfs, "/original", 0644);
    check_ok("create for rename", c);
    if (c < 0) return;
    const char *data = "original data";
    char *wbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    mem_copy(wbuf, data, 13);
    vfs_write(ramfs, c, 0, wbuf, 13);
    sys_munmap((u64)wbuf, 1);
    vfs_close(ramfs, c);

    long r = vfs_rename(ramfs, "/original", "/renamed");
    check_eq("rename", r, 0);

    u64 size;
    long h = vfs_open(ramfs, "/renamed", &size);
    check_ok("open renamed", h);
    if (h >= 0) {
        char *buf = (char *)sys_mmap(0, 1, PROT_WRITE);
        long n = vfs_read(ramfs, h, 0, buf, 64);
        check_eq("read renamed", n, 13);
        sys_munmap((u64)buf, 1);
        vfs_close(ramfs, h);
    }

    h = vfs_open(ramfs, "/original", &size);
    check_eq("open old name", h, VFS_ENOENT);

    /* rename directory */
    long md = vfs_mkdir(ramfs, "/olddir", 0755);
    check_eq("mkdir for rename", md, 0);
    r = vfs_rename(ramfs, "/olddir", "/newdir");
    check_eq("rename dir", r, 0);
    h = vfs_open(ramfs, "/newdir", &size);
    check_ok("open renamed dir", h);
    if (h >= 0) vfs_close(ramfs, h);
}

static void test_mkdir_rmdir(u64 ramfs) {
    long md = vfs_mkdir(ramfs, "/subdir", 0755);
    check_eq("mkdir", md, 0);
    md = vfs_mkdir(ramfs, "/subdir", 0755);
    check_eq("mkdir existing", md, VFS_EEXIST);

    u64 size;
    long h = vfs_open(ramfs, "/subdir", &size);
    check_ok("open dir", h);
    if (h >= 0) {
        char *name = (char *)sys_mmap(0, 1, PROT_WRITE);
        u64 type;
        long n = vfs_readdir(ramfs, h, 0, name, &type);
        check_eq("readdir empty", n, VFS_ENOENT);
        sys_munmap((u64)name, 1);
        vfs_close(ramfs, h);
    }

    /* create a file in subdir to test non-empty rmdir */
    long c2 = vfs_create(ramfs, "/subdir/file", 0644);
    check_ok("create in subdir", c2);
    if (c2 >= 0) {
        char *wbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
        mem_copy(wbuf, "x", 1);
        vfs_write(ramfs, c2, 0, wbuf, 1);
        sys_munmap((u64)wbuf, 1);
        vfs_close(ramfs, c2);
    }

    long rd = vfs_rmdir(ramfs, "/subdir");
    check_eq("rmdir non-empty", rd, VFS_ENOTEMPTY);

    long u = vfs_unlink(ramfs, "/subdir/file");
    check_eq("unlink file in subdir", u, 0);

    rd = vfs_rmdir(ramfs, "/subdir");
    check_eq("rmdir empty", rd, 0);

    h = vfs_open(ramfs, "/subdir", &size);
    check_eq("open removed dir", h, VFS_ENOENT);
}

/* two distinct files must keep private data even when written at the same
 * offset: with the old shared data_off == 0, the second write clobbered the
 * first file's bytes at that offset. */
static void test_data_isolation(u64 ramfs) {
    long c1 = vfs_create(ramfs, "/iso-a", 0644);
    check_ok("create iso-a", c1);
    long c2 = vfs_create(ramfs, "/iso-b", 0644);
    check_ok("create iso-b", c2);
    if (c1 < 0 || c2 < 0) return;

    char *wbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    char *rbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    if (!wbuf || !rbuf) {
        check_ok("isolation mmap", VFS_ENOMEM);
        return;
    }

    for (u64 i = 0; i < 64; i++) wbuf[i] = 'A';
    long w = vfs_write(ramfs, c1, 0, wbuf, 64);
    check_eq("write iso-a", w, 64);

    /* the bug: both files shared data_off == 0, so this overwrote iso-a */
    for (u64 i = 0; i < 64; i++) wbuf[i] = 'B';
    w = vfs_write(ramfs, c2, 0, wbuf, 64);
    check_eq("write iso-b", w, 64);

    u64 size;
    long h = vfs_open(ramfs, "/iso-a", &size);
    check_ok("open iso-a", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read iso-a", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'A') bad++;
        check_eq("iso-a all 'A'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    h = vfs_open(ramfs, "/iso-b", &size);
    check_ok("open iso-b", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read iso-b", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'B') bad++;
        check_eq("iso-b all 'B'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    /* write iso-a at a nonzero offset; iso-b must stay untouched */
    for (u64 i = 0; i < 64; i++) wbuf[i] = 'C';
    w = vfs_write(ramfs, c1, 1024, wbuf, 64);
    check_eq("write iso-a at 1024", w, 64);
    h = vfs_open(ramfs, "/iso-b", &size);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read iso-b again", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'B') bad++;
        check_eq("iso-b still all 'B'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    sys_munmap((u64)wbuf, 1);
    sys_munmap((u64)rbuf, 1);
    vfs_close(ramfs, c1);
    vfs_close(ramfs, c2);
    vfs_unlink(ramfs, "/iso-a");
    vfs_unlink(ramfs, "/iso-b");
}

/* path resolution: a missing non-last (intermediate) component must fail with
 * -ENOENT and must not leave a stray node behind; creating under a non-directory
 * must fail with -ENOTDIR. */
static void test_path_errors(u64 ramfs) {
    u64 size;

    /* open a path whose intermediate component does not exist */
    long h = vfs_open(ramfs, "/a/b/c", &size);
    check_eq("open missing intermediate", h, VFS_ENOENT);

    /* create a path whose intermediate component does not exist */
    long c = vfs_create(ramfs, "/deep/x/y", 0644);
    check_eq("create missing intermediate", c, VFS_ENOENT);

    /* nothing was created: /deep itself must not exist */
    h = vfs_open(ramfs, "/deep", &size);
    check_eq("open /deep (not created)", h, VFS_ENOENT);

    /* create /a as a file, then trying to create /a/b must fail -ENOTDIR */
    c = vfs_create(ramfs, "/a", 0644);
    check_ok("create /a file", c);
    if (c >= 0) {
        const char *data = "file a";
        char *wbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
        if (wbuf) {
            mem_copy(wbuf, data, 6);
            vfs_write(ramfs, c, 0, wbuf, 6);
            sys_munmap((u64)wbuf, 1);
        }
        vfs_close(ramfs, c);
    }
    c = vfs_create(ramfs, "/a/b", 0644);
    check_eq("create under a file", c, VFS_ENOTDIR);

    /* /a itself still exists as a file */
    h = vfs_open(ramfs, "/a", &size);
    check_ok("open /a still a file", h);
    if (h >= 0) vfs_close(ramfs, h);

    /* cleaning up: unlink /a so later tests are not affected */
    vfs_unlink(ramfs, "/a");
}

/* slot reuse: unlinking a file must not make a later allocation collide
 * with a live file. Fixed slots never fragment. */
static void test_slot_reuse(u64 ramfs) {
    long c1 = vfs_create(ramfs, "/slot-a", 0644);
    check_ok("create slot-a", c1);
    long c2 = vfs_create(ramfs, "/slot-b", 0644);
    check_ok("create slot-b", c2);
    long c3 = vfs_create(ramfs, "/slot-c", 0644);
    check_ok("create slot-c", c3);
    if (c1 < 0 || c2 < 0 || c3 < 0) return;

    char *wbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    char *rbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    if (!wbuf || !rbuf) {
        check_ok("slot-reuse mmap", VFS_ENOMEM);
        return;
    }

    /* distinct contents */
    for (u64 i = 0; i < 64; i++) wbuf[i] = 'A';
    vfs_write(ramfs, c1, 0, wbuf, 64);
    for (u64 i = 0; i < 64; i++) wbuf[i] = 'B';
    vfs_write(ramfs, c2, 0, wbuf, 64);
    for (u64 i = 0; i < 64; i++) wbuf[i] = 'C';
    vfs_write(ramfs, c3, 0, wbuf, 64);

    /* unlink A, freeing its slot */
    long u = vfs_unlink(ramfs, "/slot-a");
    check_eq("unlink slot-a", u, 0);

    /* create D in A's freed slot */
    long c4 = vfs_create(ramfs, "/slot-d", 0644);
    check_ok("create slot-d", c4);
    if (c4 < 0) {
        sys_munmap((u64)wbuf, 1);
        sys_munmap((u64)rbuf, 1);
        return;
    }
    for (u64 i = 0; i < 64; i++) wbuf[i] = 'D';
    vfs_write(ramfs, c4, 0, wbuf, 64);

    /* B, C and D must each read back their own content */
    u64 size;
    long h = vfs_open(ramfs, "/slot-b", &size);
    check_ok("open slot-b", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read slot-b", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'B') bad++;
        check_eq("slot-b all 'B'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    h = vfs_open(ramfs, "/slot-c", &size);
    check_ok("open slot-c", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read slot-c", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'C') bad++;
        check_eq("slot-c all 'C'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    h = vfs_open(ramfs, "/slot-d", &size);
    check_ok("open slot-d", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read slot-d", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'D') bad++;
        check_eq("slot-d all 'D'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    /* create files (without unlinking) until slots run out; must fail cleanly */
    int fills = 0;
    long last_cf = 0;
    for (int k = 0; k < 200; k++) {
        char pname[16];
        int pn = 0;
        pname[pn++] = '/'; pname[pn++] = 'f'; pname[pn++] = 'i'; pname[pn++] = 'l'; pname[pn++] = 'l';
        char tmp[8]; char *p = put_u64(tmp, (u64)k); *p = 0;
        char *q = tmp;
        while (*q) pname[pn++] = *q++;
        pname[pn] = 0;
        long cf = vfs_create(ramfs, pname, 0644);
        if (cf < 0) {
            last_cf = cf;
            break;
        }
        vfs_close(ramfs, cf);
        fills++;
    }
    check_eq("create fill eventually fails", last_cf < 0, 1);
    check_eq("create fill fails cleanly", last_cf, VFS_ENOMEM);
    /* clean up the fill files so slots are released */
    for (int k = 0; k < fills; k++) {
        char pname[16];
        int pn = 0;
        pname[pn++] = '/'; pname[pn++] = 'f'; pname[pn++] = 'i'; pname[pn++] = 'l'; pname[pn++] = 'l';
        char tmp[8]; char *p = put_u64(tmp, (u64)k); *p = 0;
        char *q = tmp;
        while (*q) pname[pn++] = *q++;
        pname[pn] = 0;
        vfs_unlink(ramfs, pname);
    }

    /* B, C, D still intact after the create storm */
    h = vfs_open(ramfs, "/slot-b", &size);
    check_ok("open slot-b again", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read slot-b again", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'B') bad++;
        check_eq("slot-b still all 'B'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    h = vfs_open(ramfs, "/slot-c", &size);
    check_ok("open slot-c again", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read slot-c again", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'C') bad++;
        check_eq("slot-c still all 'C'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    h = vfs_open(ramfs, "/slot-d", &size);
    check_ok("open slot-d again", h);
    if (h >= 0) {
        long n = vfs_read(ramfs, h, 0, rbuf, 64);
        check_eq("read slot-d again", n, 64);
        u64 bad = 0;
        for (u64 i = 0; i < 64; i++) if (rbuf[i] != 'D') bad++;
        check_eq("slot-d still all 'D'", (long)bad, 0);
        vfs_close(ramfs, h);
    }

    sys_munmap((u64)wbuf, 1);
    sys_munmap((u64)rbuf, 1);
    vfs_close(ramfs, c2);
    vfs_close(ramfs, c3);
    vfs_close(ramfs, c4);
    vfs_unlink(ramfs, "/slot-b");
    vfs_unlink(ramfs, "/slot-c");
    vfs_unlink(ramfs, "/slot-d");
}

static void test_listing(u64 ramfs) {
    u64 size;
    long h = vfs_open(ramfs, "/", &size);
    check_ok("open root", h);
    if (h < 0) return;
    char *name = (char *)sys_mmap(0, 1, PROT_WRITE);
    u64 type;
    begin();
    add("[fs] root listing:\n"); flush();
    for (u64 i = 0; vfs_readdir(ramfs, h, i, name, &type) == 0; i++) {
        begin();
        add("  "); add(name); add(type == VFS_DIR ? "/\n" : "\n");
        flush();
    }
    sys_munmap((u64)name, 1);
    vfs_close(ramfs, h);
}

void _start(void) {
    console = (u64)ns_lookup("console");
    u64 ramfs = (u64)ns_lookup("ramfs");

    begin();
    add("[fs] ramfs test starting\n"); flush();

    test_basic(ramfs);
    test_rename(ramfs);
    test_mkdir_rmdir(ramfs);
    test_data_isolation(ramfs);
    test_path_errors(ramfs);
    test_slot_reuse(ramfs);
    test_listing(ramfs);

    begin();
    add("[fs] all tests completed\n"); flush();
    sys_exit();
}