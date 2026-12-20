/* ulib.h - tiny freestanding runtime for userspace programs (no libc). */
#ifndef ULIB_H
#define ULIB_H
#include "../abi.h"

struct msg { u64 from, tag, a, b, map_va, map_n; };

/* send a message, optionally granting `pages` pages starting at `va` (must be mmap'd memory) */
static inline long sys_send_pages(u64 dest, u64 tag, u64 a, u64 b, u64 va, u64 pages, int writable) {
    register u64 r10 __asm__("r10") = b;
    register u64 r8 __asm__("r8") = va;
    register u64 r9 __asm__("r9") = pages | (writable ? GRANT_WRITE : 0);
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_SEND), "D"(dest), "S"(tag), "d"(a), "r"(r10), "r"(r8), "r"(r9)
                     : "memory");
    return ret;
}
static inline long sys_send(u64 dest, u64 tag, u64 a, u64 b) {
    return sys_send_pages(dest, tag, a, b, 0, 0, 0);
}

/* receive. `from` = only accept this sender (>= 16 means anyone); pages granted by the
 * sender are mapped at win_va (up to win_pages). */
static inline void sys_recv_ex(struct msg *m, u64 from, u64 win_va, u64 win_pages) {
    register u64 r8 __asm__("r8");
    register u64 r9 __asm__("r9");
    u64 sender, tag = win_va, a = win_pages, b = from;
    __asm__ volatile("int $0x80" : "=a"(sender), "+D"(tag), "+S"(a), "+d"(b), "=r"(r8), "=r"(r9)
                     : "a"((u64)SYS_RECV) : "memory");
    m->from = sender; m->tag = tag; m->a = a; m->b = b; m->map_va = r8; m->map_n = r9;
}
static inline void sys_recv_win(struct msg *m, u64 win_va, u64 win_pages) {
    sys_recv_ex(m, (u64)-1, win_va, win_pages);
}
static inline void sys_recv(struct msg *m) { sys_recv_ex(m, (u64)-1, 0, 0); }
static inline void sys_recv_from(struct msg *m, u64 from) { sys_recv_ex(m, from, 0, 0); }

static inline long sys_mmap(u64 hint, u64 pages, u64 prot) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_MMAP), "D"(hint), "S"(pages), "d"(prot) : "memory");
    return ret;
}
static inline long sys_munmap(u64 va, u64 pages) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_MUNMAP), "D"(va), "S"(pages) : "memory");
    return ret;
}

static inline long sys_spawn(const char *name, u64 flags, u64 arg0, u64 arg1) {
    register u64 r10 __asm__("r10") = arg1;
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_SPAWN), "D"(name), "S"(flags), "d"(arg0), "r"(r10)
                     : "memory");
    return ret;
}

static inline long sys_initrd_map(u64 *size) {
    long va; u64 sz;
    __asm__ volatile("int $0x80" : "=a"(va), "=d"(sz) : "a"((u64)SYS_INITRD_MAP) : "memory");
    *size = sz;
    return va;
}

static inline long sys_watch(void) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_WATCH) : "memory");
    return ret;
}
static inline long sys_task_create(const char *name, u64 creator) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_TASK_CREATE), "D"(name), "S"(creator) : "memory");
    return ret;
}
static inline long sys_task_map(u64 tid, u64 dst, u64 src, u64 pages, u64 prot) {
    register u64 r10 __asm__("r10") = pages;
    register u64 r8 __asm__("r8") = prot;
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_TASK_MAP), "D"(tid), "S"(dst), "d"(src), "r"(r10), "r"(r8)
                     : "memory");
    return ret;
}
static inline long sys_task_start(u64 tid, u64 entry, u64 rsp, u64 a0, u64 a1, u64 flags) {
    register u64 r10 __asm__("r10") = a0;
    register u64 r8 __asm__("r8") = a1;
    register u64 r9 __asm__("r9") = flags;
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_TASK_START), "D"(tid), "S"(entry), "d"(rsp),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "memory");
    return ret;
}
static inline long sys_task_destroy(u64 tid) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_TASK_DESTROY), "D"(tid) : "memory");
    return ret;
}

/* ---- Linux personality server calls ---------------------------------------------- */
static inline long lx_getregs(u64 tid, struct lx_regs *r) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_LX_GETREGS), "D"(tid), "S"(r) : "memory");
    return ret;
}
static inline long lx_setregs(u64 tid, const struct lx_regs *r) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_LX_SETREGS), "D"(tid), "S"(r) : "memory");
    return ret;
}
static inline long lx_copy(u64 tid, u64 client_va, u64 server_va, u64 len, int to_client) {
    register u64 r10 __asm__("r10") = len;
    register u64 r8 __asm__("r8") = (u64)to_client;
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_LX_COPY), "D"(tid), "S"(client_va), "d"(server_va), "r"(r10), "r"(r8)
                     : "memory");
    return ret;
}
static inline long lx_reply(u64 tid, long value) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_LX_REPLY), "D"(tid), "S"(value) : "memory");
    return ret;
}
static inline long lx_map(u64 tid, u64 client_va, u64 server_va, u64 pages, u64 prot) {
    register u64 r10 __asm__("r10") = pages;
    register u64 r8 __asm__("r8") = prot;
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_LX_MAP), "D"(tid), "S"(client_va), "d"(server_va), "r"(r10), "r"(r8)
                     : "memory");
    return ret;
}
static inline long lx_unmap(u64 tid, u64 client_va, u64 pages) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_LX_UNMAP), "D"(tid), "S"(client_va), "d"(pages) : "memory");
    return ret;
}
static inline long lx_setfs(u64 tid, u64 base) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_LX_SETFS), "D"(tid), "S"(base) : "memory");
    return ret;
}
static inline long lx_fork(u64 tid, u64 child_stack) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_LX_FORK), "D"(tid), "S"(child_stack) : "memory");
    return ret;
}
static inline long lx_exec(u64 tid, u64 newtid, u64 entry, u64 rsp) {
    register u64 r10 __asm__("r10") = rsp;
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_LX_EXEC), "D"(tid), "S"(newtid), "d"(entry), "r"(r10) : "memory");
    return ret;
}
static inline long sys_task_give(u64 tid, u64 owner) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_TASK_GIVE), "D"(tid), "S"(owner) : "memory");
    return ret;
}
static inline long lx_kill(u64 tid) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_LX_KILL), "D"(tid) : "memory");
    return ret;
}

static inline u64 sys_clock(u64 which) {                  /* 0: ns since 1970 (UTC); 1: ns since boot */
    u64 ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_CLOCK), "D"(which) : "memory");
    return ret;
}
static inline long sys_timer_set(u64 deadline_ns) {       /* one timer per task; 0 cancels */
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_TIMER_SET), "D"(deadline_ns) : "memory");
    return ret;
}
static inline long sys_irq_register(u64 irq) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_IRQ_REGISTER), "D"(irq) : "memory");
    return ret;
}
static inline long sys_irq_ack(u64 irq) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_IRQ_ACK), "D"(irq) : "memory");
    return ret;
}

static inline u64 sys_virtio_blk_bar(void) {
    u64 ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_VIRTIO_BLK_BAR) : "memory");
    return ret;
}

static inline u64 sys_virtio_blk_legacy(void) {
    u64 ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_VIRTIO_BLK_LEGACY) : "memory");
    return ret;
}

/* block device syscalls (SPAWN_BLK) */
static inline long sys_blk_read(u64 sector, void *buf, u32 sectors) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_BLK_READ), "D"(sector), "S"(buf), "d"(sectors) : "memory");
    return ret;
}
static inline long sys_blk_write(u64 sector, const void *buf, u32 sectors) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_BLK_WRITE), "D"(sector), "S"(buf), "d"(sectors) : "memory");
    return ret;
}
static inline long sys_blk_flush(void) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"((u64)SYS_BLK_FLUSH) : "memory");
    return ret;
}
static inline long sys_blk_identify(struct blk_identify *id) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_BLK_IDENTIFY), "D"(id) : "memory");
    return ret;
}

static inline u64 sys_map_phys(u64 phys, u64 va_hint, u64 pages, u64 prot) {
    register u64 r10 __asm__("r10") = prot;
    u64 ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_MAP_PHYS), "D"(phys), "S"(va_hint), "d"(pages), "r"(r10)
                     : "memory");
    return ret;
}

/* non-blocking reply: only delivers if dest is in T_RECV waiting for this sender */
static inline long sys_reply(u64 dest, u64 tag, u64 a, u64 b, u64 va, u64 pages, int writable) {
    register u64 r10 __asm__("r10") = b;
    register u64 r8 __asm__("r8") = va;
    register u64 r9 __asm__("r9") = pages | (writable ? GRANT_WRITE : 0);
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_REPLY), "D"(dest), "S"(tag), "d"(a), "r"(r10), "r"(r8), "r"(r9)
                     : "memory");
    return ret;
}
static inline long sys_reply_simple(u64 dest, u64 tag, u64 a, u64 b) {
    return sys_reply(dest, tag, a, b, 0, 0, 0);
}

/* send with timeout: timeout_ns in upper 32 bits of r9 */
static inline long sys_send_to(u64 dest, u64 tag, u64 a, u64 b, u64 va, u64 pages, int writable, u64 timeout_ns) {
    register u64 r10 __asm__("r10") = b;
    register u64 r8 __asm__("r8") = va;
    register u64 r9 __asm__("r9") = (pages | (writable ? GRANT_WRITE : 0)) | (timeout_ns << 32);
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"((u64)SYS_SEND_TO), "D"(dest), "S"(tag), "d"(a), "r"(r10), "r"(r8), "r"(r9)
                     : "memory");
    return ret;
}
static inline long sys_send_to_simple(u64 dest, u64 tag, u64 a, u64 b, u64 timeout_ns) {
    return sys_send_to(dest, tag, a, b, 0, 0, 0, timeout_ns);
}

/* recv with timeout: timeout_ns passed in r10 (free for recv) */
static inline long sys_recv_to(struct msg *m, u64 from, u64 win_va, u64 win_pages, u64 timeout_ns) {
    register u64 r10 __asm__("r10") = timeout_ns;
    register u64 r8 __asm__("r8");
    register u64 r9 __asm__("r9");
    u64 sender, tag = win_va, a = win_pages, b = from;
    __asm__ volatile("int $0x80" : "=a"(sender), "+D"(tag), "+S"(a), "+d"(b), "=r"(r8), "=r"(r9)
                     : "a"((u64)SYS_RECV_TO), "r"(r10)
                     : "memory");
    m->from = sender; m->tag = tag; m->a = a; m->b = b; m->map_va = r8; m->map_n = r9;
    return sender;
}
static inline long sys_recv_to_simple(struct msg *m, u64 timeout_ns) {
    return sys_recv_to(m, (u64)-1, 0, 0, timeout_ns);
}

static inline __attribute__((noreturn)) void sys_exit(void) {
    __asm__ volatile("int $0x80" :: "a"((u64)SYS_EXIT));
    for (;;) {}
}

/* request/reply helper */
static inline u64 call(u64 dest, u64 tag, u64 a, u64 b) {
    struct msg m;
    sys_send(dest, tag, a, b);
    sys_recv_from(&m, dest);
    return m.a;
}

/* send up to 16 chars to the console server in a single message */
static inline void print16(u64 console, const char *s) {
    union { u64 w[2]; char c[16]; } u = { { 0, 0 } };
    for (int i = 0; i < 16 && s[i]; i++) u.c[i] = s[i];
    sys_send(console, MSG_PRINT, u.w[0], u.w[1]);
}

static inline char *put_u64(char *p, u64 v) {
    char tmp[20]; int n = 0;
    do { tmp[n++] = '0' + v % 10; v /= 10; } while (v);
    while (n) *p++ = tmp[--n];
    return p;
}

/* "[X] a<op>b=r\n" */
static inline void report(u64 console, char who, u64 a, char op, u64 b, u64 r) {
    char line[17] = {0}, *p = line;
    *p++ = '['; *p++ = who; *p++ = ']'; *p++ = ' ';
    p = put_u64(p, a); *p++ = op; p = put_u64(p, b); *p++ = '=';
    p = put_u64(p, r); *p++ = '\n';
    print16(console, line);
}

/* ---- name service (init, task 0) ---------------------------------------------- */
static inline void pack_name(const char *s, u64 w[2]) {
    union { u64 w[2]; char c[16]; } u = { { 0, 0 } };
    for (int i = 0; i < 16 && s[i]; i++) u.c[i] = s[i];
    w[0] = u.w[0]; w[1] = u.w[1];
}
static inline long ns_register(const char *name) {
    u64 w[2]; struct msg m;
    pack_name(name, w);
    if (sys_send(NS_TASK, NS_REGISTER, w[0], w[1]) < 0) return -1;
    sys_recv_from(&m, NS_TASK);
    return (long)m.a;
}
static inline long ns_lookup(const char *name) {         /* waits until the name exists */
    u64 w[2]; struct msg m;
    pack_name(name, w);
    if (sys_send(NS_TASK, NS_LOOKUP, w[0], w[1]) < 0) return -1;
    sys_recv_from(&m, NS_TASK);
    return (long)m.a;
}

/* ---- process manager client ------------------------------------------------------ */
static inline long pm_spawn_tag(u64 pm, u64 tag, const char *name, u64 arg0, u64 arg1) {
    long r = sys_mmap(0, 1, PROT_WRITE);
    if (r == -1) return -1;
    char *p = (char *)r;
    u64 n = 0;
    while (name[n] && n < 255) { p[n] = name[n]; n++; }
    p[n] = 0;
    struct msg m;
    long s = sys_send_pages(pm, tag, n, (arg0 & 0xFFFFFFFFULL) | (arg1 << 32), (u64)p, 1, 0);
    sys_munmap((u64)p, 1);
    if (s < 0) return -1;
    sys_recv_from(&m, pm);
    return (long)m.a;
}

static inline long pm_spawn(u64 pm, const char *name, u64 a0, u64 a1) {
    return pm_spawn_tag(pm, PM_SPAWN, name, a0, a1);
}
static inline long pm_spawn_linux(u64 pm, const char *name) {
    return pm_spawn_tag(pm, PM_SPAWN_LINUX, name, 0, 0);
}

static inline void mem_copy(void *d, const void *s, u64 n) {
    u8 *p = d; const u8 *q = s;
    while (n--) *p++ = *q++;
}
static inline void outw(u16 port, u16 v) { __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(port)); }
static inline void outl(u16 port, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(port)); }
static inline void outb(u16 port, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(port)); return v; }
#endif
