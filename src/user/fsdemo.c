/* fsdemo - exercises the VFS: ls /, ls /etc, cat /etc/motd, stat of a missing file. */
#include "vfsc.h"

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
static void flush(u64 console) {                    /* hand the page to the console, zero-copy */
    sys_send_pages(console, MSG_PRINT_PAGE, pos, 0, (u64)page, 1, 0);
    sys_munmap((u64)page, 1);
}

static void ls(u64 console, u64 vfs, const char *path) {
    long h = vfs_open(vfs, path, 0);
    begin();
    add("[fs] ls "); add(path); add("\n");
    if (h < 0) { add("  error "); add_num(h); add("\n"); flush(console); return; }
    char *name = (char *)sys_mmap(0, 1, PROT_WRITE);
    u64 type;
    for (u64 i = 0; vfs_readdir(vfs, (u64)h, i, name, &type) == 0; i++) {
        add("  "); add(name); add(type == VFS_DIR ? "/\n" : "\n");
    }
    sys_munmap((u64)name, 1);
    vfs_close(vfs, (u64)h);
    flush(console);
}

static void cat(u64 console, u64 vfs, const char *path) {
    u64 size;
    long h = vfs_open(vfs, path, &size);
    begin();
    add("[fs] cat "); add(path); add("\n");
    flush(console);
    if (h < 0) return;
    char *buf = (char *)sys_mmap(0, 1, PROT_WRITE);   /* the VFS writes straight into this page */
    long n = vfs_read(vfs, (u64)h, 0, buf, size > 4096 ? 4096 : size);
    if (n > 0) sys_send_pages(console, MSG_PRINT_PAGE, (u64)n, 0, (u64)buf, 1, 0);
    sys_munmap((u64)buf, 1);
    vfs_close(vfs, (u64)h);
}

void _start(void) {
    u64 console = (u64)ns_lookup("console"), vfs = (u64)ns_lookup("vfs");
    ls(console, vfs, "/");
    ls(console, vfs, "/etc");
    ls(console, vfs, "/bin");
    cat(console, vfs, "/etc/motd");
    cat(console, vfs, "/hello.txt");

    u64 type = 0;
    long r = vfs_stat(vfs, "/nope", &type);
    begin();
    add("[fs] stat /nope = "); add_num(r); add("\n");
    flush(console);
    sys_exit();
}
