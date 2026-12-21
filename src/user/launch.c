/* launch - the first "session". Finds the servers by name and starts programs via procmgr. */
#include "ulib.h"
#include "vfsc.h"

#define BLK_READ    0x400
#define BLK_WRITE   0x401
#define BLK_FLUSH   0x402
#define BLK_IDENTIFY 0x403
#define VFS_MOUNT    0x10C

#define BLK_IDENT_CAPACITY  0
#define BLK_IDENT_BLK_SIZE  8
#define BLK_IDENT_SIZE_MAX  12
#define BLK_IDENT_SEG_MAX   16

static long pm;

static void wait_dead(long id) {                      /* block until that task is gone */
    struct msg m;
    for (;;) { sys_recv(&m); if (m.from == KERNEL_FROM && m.tag == MSG_TASK_DIED && m.a == (u64)id) return; }
}
static void run_linux(const char *cmd) {              /* start a Linux program and wait for it */
    long id = pm_spawn_linux(pm, cmd);
    if (id >= 0) wait_dead(id);
}

/* test the blkdev service */
static void test_blkdev(long console) {
    long blkdev = ns_lookup("blkdev");
    if (blkdev < 0) {
        print16(console, "[blkdev] not found\n");
        return;
    }
    print16(console, "[blkdev] found\n");

    struct msg m;
    u64 window = (u64)sys_mmap(0, 1, PROT_WRITE);
    if (!window) {
        print16(console, "[blkdev] mmap failed\n");
        return;
    }

    /* BLK_IDENTIFY */
    u64 ident_va = (u64)sys_mmap(0, 1, PROT_WRITE);
    if (!ident_va) {
        print16(console, "[blkdev] mmap failed\n");
        sys_munmap(window, 1);
        return;
    }
    sys_send_pages(blkdev, BLK_IDENTIFY, 0, 0, ident_va, 1, 1);  /* grant 1 page writable */
    sys_recv_from(&m, blkdev);
    if (m.a != 0) {
        print16(console, "[blkdev] identify failed\n");
        sys_munmap(ident_va, 1);
        sys_munmap(window, 1);
        return;
    }
    u8 *p = (u8 *)ident_va;  /* read from the page WE granted */
    u64 capacity = *(u64 *)(p + BLK_IDENT_CAPACITY);
    u32 blk_size = *(u32 *)(p + BLK_IDENT_BLK_SIZE);
    u32 size_max = *(u32 *)(p + BLK_IDENT_SIZE_MAX);
    u32 seg_max = *(u32 *)(p + BLK_IDENT_SEG_MAX);
    char buf[32];
    print16(console, "[blkdev] capacity: ");
    u64 n = capacity; int i = 0;
    do { buf[i++] = '0' + n % 10; n /= 10; } while (n);
    while (i--) sys_send(console, MSG_PRINT, (u64)buf[i], 0);
    sys_send(console, MSG_PRINT, (u64)' ', 0);
    print16(console, "sectors\n");
    print16(console, "[blkdev] block size: ");
    n = blk_size; i = 0;
    do { buf[i++] = '0' + n % 10; n /= 10; } while (n);
    while (i--) sys_send(console, MSG_PRINT, (u64)buf[i], 0);
    sys_send(console, MSG_PRINT, (u64)'\n', 0);

    /* BLK_READ sector 0 */
    u64 read_va = (u64)sys_mmap(0, 1, PROT_WRITE);
    if (read_va) {
        sys_send_pages(blkdev, BLK_READ, 0 | (1ULL << 32), 0, read_va, 1, 1);  /* sector 0, count 1 */
        sys_recv_from(&m, blkdev);
        if (m.a > 0) {
            print16(console, "[blkdev] read sector 0 OK (");
            n = m.a; i = 0;
            do { buf[i++] = '0' + n % 10; n /= 10; } while (n);
            while (i--) sys_send(console, MSG_PRINT, (u64)buf[i], 0);
            sys_send(console, MSG_PRINT, (u64)' ', 0);
            sys_send(console, MSG_PRINT, (u64)'b', 0);
            sys_send(console, MSG_PRINT, (u64)'y', 0);
            sys_send(console, MSG_PRINT, (u64)'t', 0);
            sys_send(console, MSG_PRINT, (u64)'e', 0);
            sys_send(console, MSG_PRINT, (u64)'s', 0);
            sys_send(console, MSG_PRINT, (u64)')', 0);
            sys_send(console, MSG_PRINT, (u64)'\n', 0);
            /* Check for "virt" signature at offset 0x1fe (MBR) or just print first bytes */
        } else {
            print16(console, "[blkdev] read failed\n");
        }
        sys_munmap(read_va, 1);
    }

    /* BLK_WRITE sector 1 with test pattern */
    u64 write_va = (u64)sys_mmap(0, 1, PROT_WRITE);
    if (write_va) {
        for (int j = 0; j < 512; j++) ((u8 *)write_va)[j] = (u8)(j ^ 0xAA);
        sys_send_pages(blkdev, BLK_WRITE, 1 | (1ULL << 32), 0, write_va, 1, 1);  /* sector 1, count 1 */
        sys_recv_from(&m, blkdev);
        if (m.a > 0) {
            print16(console, "[blkdev] write sector 1 OK\n");
        } else {
            print16(console, "[blkdev] write failed\n");
        }
        sys_munmap(write_va, 1);
    }

    /* BLK_FLUSH */
    sys_send(blkdev, BLK_FLUSH, 0, 0);
    sys_recv_from(&m, blkdev);
    if (m.a == 0) {
        print16(console, "[blkdev] flush OK\n");
    } else {
        print16(console, "[blkdev] flush failed\n");
    }

    sys_munmap(window, 1);
    print16(console, "[blkdev] test complete\n");
}

/* test ext4fs via VFS: read /disk/hello.txt */
static void test_ext4(long console) {
    long vfs = ns_lookup("vfs");
    if (vfs < 0) {
        print16(console, "[ext4] vfs not found\n");
        return;
    }
    u64 size = 0;
    long h = vfs_open(vfs, "/disk/hello.txt", &size);
    if (h < 0) {
        print16(console, "[ext4] open /disk/hello.txt failed\n");
        return;
    }
    print16(console, "[ext4] opened /disk/hello.txt, size ");
    char nbuf[16]; u64 n = size; int i = 0;
    do { nbuf[i++] = '0' + n % 10; n /= 10; } while (n);
    while (i--) sys_send(console, MSG_PRINT, (u64)nbuf[i], 0);
    sys_send(console, MSG_PRINT, (u64)'\n', 0);
    char *rbuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    if (rbuf) {
        long nr = vfs_read(vfs, h, 0, rbuf, size > 4096 ? 4096 : size);
        if (nr > 0) sys_send_pages(console, MSG_PRINT_PAGE, (u64)nr, 0, (u64)rbuf, 1, 0);
        else { print16(console, "[ext4] read failed\n"); }
        sys_munmap((u64)rbuf, 1);
    }
    vfs_close(vfs, h);
}

void _start(u64 has_blk) {                                        /* bit 0: a block device is present */
    long console = ns_lookup("console");
    pm = ns_lookup("procmgr");
    sys_watch();
    print16(console, "[launch] up\n");

    pm_spawn(pm, "math", 0, 0);
    pm_spawn(pm, "client-a", 0, 0);
    pm_spawn(pm, "client-b", 0, 0);
    pm_spawn(pm, "fsdemo", 0, 0);
    if (pm_spawn(pm, "nope", 0, 0) < 0)                           /* error path demo */
        print16(console, "[pm] nope: -1\n");

    if (has_blk & 1) {
        test_blkdev(console);

        /* Mount the ext4 filesystem service at /disk so the session can access
         * the disk image's files (e.g. /disk/hello.txt).  The path travels in a
         * grantable mmap'd page: stack pages are outside the grantable range. */
        {
            long vfs = ns_lookup("vfs");
            long fs = ns_lookup("ext4fs");
            if (vfs >= 0 && fs >= 0) {
                char *mp = (char *)sys_mmap(0, 1, PROT_WRITE);
                if (mp) {
                    mp[0] = '/'; mp[1] = 'd'; mp[2] = 'i'; mp[3] = 's'; mp[4] = 'k'; mp[5] = 0;
                    struct msg m;
                    sys_send_pages(vfs, VFS_MOUNT, 5, (u64)fs, (u64)mp, 1, 0);
                    sys_recv_from(&m, vfs);
                    if (m.a == 0) print16(console, "[launch] ext4 mounted at /disk\n");
                    else { print16(console, "[launch] mount failed\n"); }
                    sys_munmap((u64)mp, 1);
                } else {
                    print16(console, "[launch] mount: mmap failed\n");
                }
            } else {
                print16(console, "[launch] mount: vfs/ext4fs not found\n");
            }
        }

        test_ext4(console);
    } else {
        print16(console, "[launch] no block device: skipping blkdev/ext4 tests\n");
    }

    run_linux("hello-raw");                                       /* a Linux program, no libc */
    run_linux("hello-musl");                                      /* a real musl-libc program */
    run_linux("syscall-nr-test");                                 /* Linux syscall dispatch numbers */
    run_linux("file-test");                                       /* N3: open(O_CREAT) on ramfs */
    run_linux("proc-test");                                       /* fork, wait, pipes, execve, kill */
    run_linux("toybox echo hello from toybox");
    run_linux("toybox uname -a");
    run_linux("toybox pwd");
    run_linux("toybox ls /");
    run_linux("toybox ls -l /etc");
    run_linux("toybox cat /etc/motd");
    run_linux("toybox wc /hello.txt /etc/motd");
    run_linux("toybox head -n 1 /etc/motd");
    run_linux("toybox stat /hello.txt");
    run_linux("toybox sh -c 'ls / | wc -l'");                  /* a pipeline run by Toybox's shell */
    run_linux("toybox cat /nope");
    run_linux("toybox mkdir /newdir");
    long t = pm_spawn(pm, "ns-test", 0, 0);              /* S4 regression test */
    if (t >= 0) wait_dead(t);
    else print16(console, "[test] no ns-test\n");
    long e = pm_spawn(pm, "elf-test", 0, 0);            /* S13 regression test */
    if (e >= 0) wait_dead(e);
    else print16(console, "[test] no elf-test\n");
    long f = pm_spawn(pm, "esc-test", 0, 0);            /* S14 regression test */
    if (f >= 0) wait_dead(f);
    else print16(console, "[test] no esc-test\n");
    long s = pm_spawn(pm, "fs-test", 0, 0);             /* Phase 1: ramfs regression test */
    if (s >= 0) wait_dead(s);
    else print16(console, "[test] no fs-test\n");
    sys_exit();
}
