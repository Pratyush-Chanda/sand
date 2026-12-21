/* blkdev - block device service for VirtIO block devices (thin IPC frontend) */
#include "ulib.h"
#include <stdbool.h>

#define NULL ((void *)0)

/* blkdev protocol */
#define BLK_READ    0x400
#define BLK_WRITE   0x401
#define BLK_FLUSH   0x402
#define BLK_IDENTIFY 0x403

#define BLK_IDENT_CAPACITY  0
#define BLK_IDENT_BLK_SIZE  8
#define BLK_IDENT_SIZE_MAX  12
#define BLK_IDENT_SEG_MAX   16

/* Global state */
static u64 blk_capacity = 0;
static u32 blk_blk_size = 512;

/* blkdev expects arg0 = physical BAR address, arg1 = 0 (legacy) or 1 (modern) */
void _start(u64 arg0, u64 arg1) {
    long console = ns_lookup("console");

    /* Register as blkdev service */
    if (ns_register("blkdev") < 0) {
        if (console > 0) print16(console, "[blkdev] ns_register failed\n");
        sys_exit();
    }
    if (console > 0) print16(console, "[blkdev] registered\n");

    /* Initialize block device via kernel syscalls */
    struct blk_identify ident;
    long ret = sys_blk_identify(&ident);
    if (ret < 0) {
        if (console > 0) print16(console, "[blkdev] identify failed\n");
        sys_exit();
    }
    blk_capacity = ident.capacity;
    blk_blk_size = ident.blk_size;
    if (console > 0) {
        print16(console, "[blkdev] capacity=");
        char buf[20]; int n = 0;
        u64 v = blk_capacity;
        do { buf[n++] = '0' + v % 10; v /= 10; } while (v);
        while (n--) sys_send(console, MSG_PRINT, (u64)buf[n], 0);
        sys_send(console, MSG_PRINT, (u64)' ', 0);
        print16(console, "blk_size=");
        v = blk_blk_size; n = 0;
        do { buf[n++] = '0' + v % 10; v /= 10; } while (v);
        while (n--) sys_send(console, MSG_PRINT, (u64)buf[n], 0);
        sys_send(console, MSG_PRINT, (u64)'\n', 0);
    }

    /* Main loop */
    u64 window = (u64)sys_mmap(0, 1, PROT_WRITE);
    if (!window) {
        sys_exit();
    }

    while (1) {
        struct msg m;
        sys_recv_win(&m, window, 1);

        u64 reply_a = 0, reply_b = 0;

        switch (m.tag) {
            case BLK_READ: {
                u64 sector = m.a & 0xFFFFFFFF;
                u32 count = m.a >> 32;
                if (count == 0 || sector + count > blk_capacity) {
                    reply_a = -22; /* EINVAL */
                    break;
                }
                long r = sys_blk_read(sector, (void *)m.map_va, count);
                reply_a = r >= 0 ? r : -5; /* EIO */
                break;
            }
            case BLK_WRITE: {
                u64 sector = m.a & 0xFFFFFFFF;
                u32 count = m.a >> 32;
                if (count == 0 || sector + count > blk_capacity) {
                    reply_a = -22; /* EINVAL */
                    break;
                }
                long r = sys_blk_write(sector, (const void *)m.map_va, count);
                reply_a = r >= 0 ? r : -5; /* EIO */
                break;
            }
            case BLK_FLUSH: {
                long r = sys_blk_flush();
                reply_a = r;
                break;
            }
            case BLK_IDENTIFY: {
                u8 *p = (u8 *)m.map_va;
                *(u64 *)(p + BLK_IDENT_CAPACITY) = blk_capacity;
                *(u32 *)(p + BLK_IDENT_BLK_SIZE) = blk_blk_size;
                *(u32 *)(p + BLK_IDENT_SIZE_MAX) = 0;
                *(u32 *)(p + BLK_IDENT_SEG_MAX) = 0;
                reply_a = 0;
                break;
            }
            default:
                reply_a = -38; /* ENOSYS */
                break;
        }

        /* Use blocking sys_send (not non-blocking sys_reply_simple) so the reply
         * isn't dropped if the client hasn't re-entered T_RECV yet.  The client
         * is guaranteed to be waiting for this reply since it sent us the request. */
        sys_send(m.from, MSG_REPLY, reply_a, reply_b);
    }
}