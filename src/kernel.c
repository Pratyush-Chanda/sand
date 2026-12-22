/* kernel.c - the whole microkernel: traps, address spaces, scheduler, IPC with
 *            page grants, anonymous memory, initrd (tar), ELF loader, spawn. */
#include "abi.h"

/* ---- libc-free helpers (gcc may emit calls to these) ------------------ */
void *memset(void *d, int c, unsigned long n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, unsigned long n) {
    u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d;
}

/* ---- x86 helpers ------------------------------------------------------ */
static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void write_cr3(u64 v) { __asm__ volatile("mov %0,%%cr3" :: "r"(v) : "memory"); }
static u64 read_cr3(void) { u64 v; __asm__ volatile("mov %%cr3,%0" : "=r"(v)); return v; }
static u64 read_cr2(void) { u64 v; __asm__ volatile("mov %%cr2,%0" : "=r"(v)); return v; }
static u64 rdmsr(u32 msr) { u32 lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr)); return ((u64)hi << 32) | lo; }
static void wrmsr(u32 msr, u64 v) { __asm__ volatile("wrmsr" :: "c"(msr), "a"((u32)v), "d"((u32)(v >> 32))); }
static void fxsave(void *p)  { __asm__ volatile("fxsave (%0)" :: "r"(p) : "memory"); }
static void fxrstor(void *p) { __asm__ volatile("fxrstor (%0)" :: "r"(p) : "memory"); }
static void invlpg(u64 va) { __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory"); }

/* ---- debug serial (kernel-side, boot messages and panics only) -------- */
static void kputc(char c) {
    while (!(inb(0x3FD) & 0x20)) {}
    outb(0x3F8, (u8)c);
}
static void kputs(const char *s) { while (*s) kputc(*s++); }
/* print a name that came from user space: a task name or a path is data, not text, so
 * anything that is not printable ASCII is shown as '?' instead of reaching the log as it is */
static void kputs_name(const char *s, int max) {
    for (int i = 0; i < max && s[i]; i++)
        kputc((s[i] >= 0x20 && s[i] < 0x7F) ? s[i] : '?');
}
static void khex(u64 v) {
    kputs("0x");
    for (int i = 60; i >= 0; i -= 4) kputc("0123456789abcdef"[(v >> i) & 15]);
}
static void kdec(u64 v) {
    char b[21]; int n = 0;
    do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) kputc(b[--n]);
}
static void serial_init(void) {
    outb(0x3F9, 0x00); outb(0x3FB, 0x80); outb(0x3F8, 0x01); outb(0x3F9, 0x00);
    outb(0x3FB, 0x03); outb(0x3FA, 0xC7); outb(0x3FC, 0x0B);
}
static __attribute__((noreturn)) void halt(void) {
    outl(0xF4, 0);                         /* QEMU isa-debug-exit, ignored on real HW */
    for (;;) __asm__ volatile("cli; hlt");
}
static __attribute__((noreturn)) void panic(const char *msg) {
    kputs("[kernel] PANIC: "); kputs(msg); kputs("\n");
    halt();
}

/* ---- trap frame (matches push order in boot.asm) ---------------------- */
struct regs {
    u64 r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    u64 vec, err;
    u64 rip, cs, rflags, rsp, ss;
};

extern void restore_and_iret(struct regs *) __attribute__((noreturn));
extern void isr_syscall(void);
extern void isr_syscall_insn(void);
extern const u64 isr_table[48];
extern char stack_top[];
extern char pd[], pml4[];                           /* boot tables: 1 GiB identity map */
extern u32 mb_info_ptr;                             /* saved multiboot info pointer */

/* VirtIO block device BAR address (set by virtio_blk_init) */
u64 virtio_blk_bar = 0;
int virtio_blk_is_legacy = 0;

/* ---- GDT / TSS -------------------------------------------------------- */
struct tss {
    u32 r0; u64 rsp0, rsp1, rsp2; u64 r1; u64 ist[7]; u64 r2; u16 r3, iomap;
    u8 iobitmap[1024];    /* I/O permission bitmap: 8192 bits = 65536 ports; 0 = allow, 1 = deny */
} __attribute__((packed));
static struct tss tss;
static u64 gdt[7] = {
    0,
    0x00AF9A000000FFFFULL,   /* 0x08 kernel code */
    0x00CF92000000FFFFULL,   /* 0x10 kernel data */
    0x00CFF2000000FFFFULL,   /* 0x18 user data   */
    0x00AFFA000000FFFFULL,   /* 0x20 user code   */
};
#define UDATA 0x1B
#define UCODE 0x23

/* Initialise the I/O permission bitmap: deny all ports by default, then
 * allow only COM1 (0x3F8-0x3FF) for the console server. */
static void iobitmap_init(void) {
    for (int i = 0; i < 1024; i++) tss.iobitmap[i] = 0xFF;          /* deny all 65536 ports */
    /* COM1: 0x3F8-0x3FF (8 ports). Each byte covers 8 ports. Byte index = port / 8. */
    for (int port = 0x3F8; port <= 0x3FF; port++) {
        int byte = port / 8;
        int bit = port % 8;
        tss.iobitmap[byte] &= ~(1 << bit);                           /* allow this port */
    }
}

static void gdt_init(void) {
    tss.rsp0 = (u64)stack_top;
    tss.iomap = (u16)((u64)&tss.iobitmap - (u64)&tss);             /* point to our bitmap */
    iobitmap_init();                                                /* set up COM1-only access */
    u64 base = (u64)&tss, limit = sizeof tss - 1;
    gdt[5] = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
             (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;
    struct { u16 lim; u64 base; } __attribute__((packed)) gp = { sizeof gdt - 1, (u64)gdt };
    __asm__ volatile("lgdt %0" :: "m"(gp));
    __asm__ volatile(
        "pushq $0x08\n lea 1f(%%rip), %%rax\n pushq %%rax\n lretq\n 1:\n"
        "mov $0x10, %%ax\n mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%ss\n"
        ::: "rax", "memory");
    __asm__ volatile("ltr %%ax" :: "a"((u16)0x28));
}

/* ---- IDT -------------------------------------------------------------- */
struct idt_entry { u16 lo, sel; u8 ist, attr; u16 mid; u32 hi, zero; } __attribute__((packed));
static struct idt_entry idt[256];

static void idt_set(int v, u64 h, u8 attr) {
    idt[v] = (struct idt_entry){ h & 0xFFFF, 0x08, 0, attr, (h >> 16) & 0xFFFF, h >> 32, 0 };
}
static void idt_init(void) {
    for (int i = 0; i < 48; i++) idt_set(i, isr_table[i], 0x8E);
    idt_set(0x80, (u64)isr_syscall, 0xEE);          /* DPL=3: callable from user mode */
    struct { u16 lim; u64 base; } __attribute__((packed)) ip = { sizeof idt - 1, (u64)idt };
    __asm__ volatile("lidt %0" :: "m"(ip));
}

/* ---- physical frames: 4 KiB, reference counted (4..36 MiB) ------------ */
#define POOL_BASE   0x400000ULL
#define POOL_FRAMES 8192
static u8 frame_ref[POOL_FRAMES];

static int in_pool(u64 pa) { return pa >= POOL_BASE && pa < POOL_BASE + POOL_FRAMES * 4096ULL; }

u64 frame_alloc(void) {                       /* zeroed, refcount 1; 0 if out of memory */
    for (int i = 0; i < POOL_FRAMES; i++) {
        if (!frame_ref[i]) {
            frame_ref[i] = 1;
            u64 pa = POOL_BASE + (u64)i * 4096;
            memset((void *)pa, 0, 4096);             /* kernel sees all RAM identity-mapped */
            return pa;
        }
    }
    return 0;
}

/* Allocate n physically contiguous frames (zeroed, refcount 1 each). Returns base PA or 0 on failure. */
u64 frame_alloc_contiguous(int n) {
    if (n <= 0 || n > POOL_FRAMES) return 0;
    for (int i = 0; i <= POOL_FRAMES - n; i++) {
        int j;
        for (j = 0; j < n; j++) {
            if (frame_ref[i + j]) break;
        }
        if (j == n) {
            for (j = 0; j < n; j++) frame_ref[i + j] = 1;
            u64 pa = POOL_BASE + (u64)i * 4096;
            memset((void *)pa, 0, n * 4096);
            return pa;
        }
    }
    return 0;
}

/* Free n contiguous frames starting at pa. */
void frame_free_contiguous(u64 pa, int n) {
    if (!in_pool(pa) || n <= 0) return;
    int idx = (pa - POOL_BASE) / 4096;
    if (idx + n > POOL_FRAMES) return;
    for (int i = 0; i < n; i++) {
        if (frame_ref[idx + i]) frame_ref[idx + i] = 0;
    }
}
int frame_get(u64 pa) {                       /* share a frame; 0 if the count is saturated */
    if (!in_pool(pa)) return 1;
    u8 *r = &frame_ref[(pa - POOL_BASE) / 4096];
    if (*r == 255) return 0;
    (*r)++;
    return 1;
}
void frame_put(u64 pa) {
    if (!in_pool(pa)) return;
    u8 *r = &frame_ref[(pa - POOL_BASE) / 4096];
    if (*r) (*r)--;
}
u64 frames_in_use(void) {
    u64 n = 0;
    for (int i = 0; i < POOL_FRAMES; i++) if (frame_ref[i]) n++;
    return n;
}

/* Map a physical region as uncacheable (UC) by modifying boot page tables.
 * Boot tables use 2 MiB pages. We modify the PDE to set PAT=1, PCD=1, PWT=0. */
void map_uncached(u64 phys, u64 size) {
    /* Align to 2 MiB using modulo to avoid bitwise issues */
    const u64 PAGE_2M = 2ULL * 1024 * 1024;
    u64 start = phys - (phys % PAGE_2M);
    u64 end = phys + size;
    if (end % PAGE_2M) end = end - (end % PAGE_2M) + PAGE_2M;

    kputs("[kernel] map_uncached: phys="); khex(phys); kputs(" start="); khex(start); kputs(" end="); khex(end); kputc('\n');

    /* Boot page tables: PML4[0] -> PDPT[0..3] -> PD/PD1/PD2/PD3 */
    extern char pml4[];
    u64 *pml4_ = (u64 *)pml4;
    u64 *pdpt = (u64 *)(pml4_[0] & ~0xFFFULL);

    for (u64 addr = start; addr < end; addr += PAGE_2M) {
        int pdpt_idx = (addr >> 30) & 3;  /* 1 GiB per PDPT entry */
        u64 pdpt_entry = pdpt[pdpt_idx];
        u64 *pd = (u64 *)(pdpt_entry & ~0xFFFULL);
        int pd_idx = (addr >> 21) & 511;  /* 2 MiB per PDE */
        u64 pde = pd[pd_idx];
        if (pde & 1) {  /* present */
            /* Clear PAT (bit 12), set PCD (bit 4) and PWT (bit 3) for UC.
             * PAT=1 would use IA32_PAT entry 1 which defaults to write-through,
             * not uncacheable, so PCD/PWT must be used with PAT=0. */
            pd[pd_idx] = (pde & ~0x1018ULL) | 0x0018ULL;  /* PCD|PWT set, PAT clear -> UC */
            kputs("[kernel] map_uncached: PDE "); khex(addr); kputs(" -> "); khex(pd[pd_idx]); kputc('\n');
        }
    }
    /* Flush TLB and write back/invalidate all caches so the device and CPU
     * agree on RAM contents after changing the caching type (stale dirty lines
     * would otherwise make DMA-invisible writes and vice versa). */
    write_cr3(read_cr3());
    __asm__ volatile ("wbinvd" ::: "memory");
}

/* ---- initrd: a ustar tar archive passed as a multiboot module --------- */
struct mb_info { u32 flags, mem_lower, mem_upper, boot_device, cmdline, mods_count, mods_addr; };
struct mb_mod  { u32 start, end, string, reserved; };

static const u8 *initrd;
static u64 initrd_size;

static int interactive;                              /* booted with "interactive" on the kernel command line */

static int cmdline_has(const char *word) {
    const struct mb_info *mi = (const struct mb_info *)(u64)mb_info_ptr;
    if (!(mi->flags & 4) || !mi->cmdline) return 0;
    const char *c = (const char *)(u64)mi->cmdline;
    u64 n = 0;
    while (word[n]) n++;
    for (; *c; c++) {
        u64 i = 0;
        while (i < n && c[i] == word[i]) i++;
        if (i == n && (c == (const char *)(u64)mi->cmdline || c[-1] == ' ') && (c[n] == 0 || c[n] == ' ')) return 1;
    }
    return 0;
}

static void initrd_init(void) {
    const struct mb_info *mi = (const struct mb_info *)(u64)mb_info_ptr;
    if (!(mi->flags & 8) || mi->mods_count == 0) panic("no initrd module (pass -initrd)");
    const struct mb_mod *m = (const struct mb_mod *)(u64)mi->mods_addr;
    initrd = (const u8 *)(u64)m->start;
    initrd_size = m->end - m->start;
    for (u64 pa = m->start & ~0xFFFULL; pa < m->end; pa += 4096)      /* keep it out of the pool */
        if (in_pool(pa)) frame_ref[(pa - POOL_BASE) / 4096] = 1;
    kputs("[kernel] initrd at "); khex(m->start); kputs(", "); khex(initrd_size); kputs(" bytes\n");
}

static int kstreq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static u64 octal(const char *s, int n) {
    u64 v = 0;
    for (int i = 0; i < n && s[i] >= '0' && s[i] <= '7'; i++) v = v * 8 + (u64)(s[i] - '0');
    return v;
}
static const u8 *initrd_find(const char *name, u64 *size) {
    u64 off = 0;
    while (off + 512 <= initrd_size) {
        const char *h = (const char *)initrd + off;
        if (!h[0]) break;
        u64 sz = octal(h + 124, 12);
        char type = h[156];
        if (off + 512 + sz > initrd_size) break;
        if ((type == '0' || type == 0) && kstreq(h, name)) { *size = sz; return initrd + off + 512; }
        off += 512 + ((sz + 511) & ~511ULL);
    }
    return 0;
}

/* ---- tasks ------------------------------------------------------------ */
#define MAX_TASKS       16
#define MAX_MAP_PAGES   2048        /* per-task quota: mmap'd + received pages (8 MiB) */
#define MAX_CALL_PAGES  1024        /* pages per mmap call */
#define MAX_GRANT_PAGES 256         /* pages per IPC grant */
#define MAX_LX_PAGES    4096        /* per-task quota for a Linux client (16 MiB) */
enum { T_FREE, T_NEW, T_READY, T_SEND, T_RECV, T_DEAD,
       T_LXWAIT };    /* T_NEW: created, not started; T_LXWAIT: Linux task waiting for its server */
struct task {
    struct regs r;                 /* saved user context (also used as resume frame) */
    int state;
    int priv;                      /* may grant capabilities to children */
    u64 caps;                      /* SPAWN_IO / SPAWN_INITRD */
    u64 dest, tag, a, b;           /* pending outgoing message while T_SEND */
    u64 g_va, g_n, g_write;        /*   ... and its page grant */
    u64 w_va, w_n;                 /* receive window (while T_RECV, or during a recv) */
    char name[32];
    u64 cr3;                       /* this task's own PML4 (physical) */
    u64 mapped_pages;              /* quota accounting */
    u64 recv_from;                 /* while receiving: only this sender (>= MAX_TASKS = any) */
    int creator;                   /* T_NEW: the task allowed to map into and start it */
    int watching;                  /* wants MSG_TASK_DIED notifications */
    u32 death_pending;             /* bitmask: deaths not yet delivered to this task */
    int unacked;                   /* dead task: watchers that have not seen its death yet */
    int lx_server;                 /* Linux personality: server id + 1, or 0 for a native task */
    u32 lx_pending;                /* server side: clients whose syscall it has not received yet */
    u32 irq_pending;               /* interrupts it owns that have fired and not been delivered */
    u32 lx_new_pending;            /* server side: new Linux tasks it has not been told about yet */
    u64 lx_brk;                    /* Linux task: end of its loaded image (heap starts here) */
    u64 timer_deadline;            /* SYS_TIMER_SET: tick at which it fires (0 = off) */
    int timer_pending;             /* it fired and has not been delivered yet */
    u64 fs_base;                   /* thread pointer (musl TLS) */
    u8 fpu[512] __attribute__((aligned(16)));   /* x87/SSE state, saved at every trap */
};
static struct task tasks[MAX_TASKS];
static int cur;

/* ---- per-task address spaces ------------------------------------------ */
#define P_PRESENT 1ULL
#define P_WRITE   2ULL
#define P_USER    4ULL
#define USER_MIN        UVIRT_CODE_BASE
#define USER_MAX        UVIRT_STACK_TOP
#define USTACK_PAGES    16
#define ELF_MAX         UVIRT_MMAP_BASE

/* walk (optionally building) the tables down to the leaf PTE; va must be in [USER_MIN, USER_MAX) */
static u64 *pte_for(struct task *t, u64 va, int create) {
    static const int shift[3] = { 39, 30, 21 };
    u64 *tbl = (u64 *)t->cr3;
    for (int i = 0; i < 3; i++) {
        u64 idx = (va >> shift[i]) & 511;
        if (!(tbl[idx] & P_PRESENT)) {
            if (!create) return 0;
            u64 f = frame_alloc();
            if (!f) return 0;
            tbl[idx] = f | P_PRESENT | P_WRITE | P_USER;
        }
        tbl = (u64 *)(tbl[idx] & ~0xFFFULL);
    }
    return &tbl[(va >> 12) & 511];
}

/* physical address behind a user virtual address, or 0 if unmapped / not user */
static u64 user_translate(struct task *t, u64 va) {
    if (va < USER_MIN || va >= USER_MAX) return 0;
    u64 *pte = pte_for(t, va, 0);
    if (!pte || !(*pte & P_PRESENT) || !(*pte & P_USER)) return 0;
    return (*pte & ~0xFFFULL) | (va & 0xFFF);
}

static int aspace_create(struct task *t) {
    u64 *pml4_ = (u64 *)frame_alloc();
    if (!pml4_) return -1;
    t->cr3 = (u64)pml4_;                             /* set early so a failed spawn can be freed */
    u64 *pdpt = (u64 *)frame_alloc();
    if (!pdpt) return -1;
    pml4_[0] = (u64)pdpt | P_PRESENT | P_WRITE | P_USER;
    pdpt[0] = (u64)pd | P_PRESENT | P_WRITE;         /* no U bit: user can't touch 0..1 GiB */
    /* Map 4th GiB (PDPT[3] -> pd3) for device MMIO access (e.g., VirtIO BAR1 at 0xfebf1000) */
    extern char pd3[];
    pdpt[3] = (u64)pd3 | P_PRESENT | P_WRITE;        /* no U bit: kernel-only for MMIO */
    return 0;
}

/* give every frame and table of a (dead) task back */
static void aspace_free(struct task *t) {
    if (!t->cr3) return;
    u64 *top = (u64 *)t->cr3;
    if (top[0] & P_PRESENT) {
        u64 *pdpt = (u64 *)(top[0] & ~0xFFFULL);
        for (u64 i = 1; (i << 30) < USER_MAX; i++) {  /* user space is only PDPT entry 1 ([1 GiB, 2 GiB)) */
            if (!(pdpt[i] & P_PRESENT)) continue;
            u64 *pdir = (u64 *)(pdpt[i] & ~0xFFFULL);
            for (int j = 0; j < 512; j++) {
                if (!(pdir[j] & P_PRESENT)) continue;
                if (pdir[j] & 0x80ULL) continue;     /* 2 MiB huge page, not a page table */
                u64 *pt = (u64 *)(pdir[j] & ~0xFFFULL);
                for (int k = 0; k < 512; k++)
                    if (pt[k] & P_PRESENT) frame_put(pt[k] & ~0xFFFULL);
                frame_put((u64)pt);
            }
            frame_put((u64)pdir);
        }
        frame_put((u64)pdpt);
    }
    frame_put((u64)top);
    t->cr3 = 0;
}

/* ---- anonymous memory -------------------------------------------------- */
static int range_free(struct task *t, u64 va, u64 n) {
    for (u64 i = 0; i < n; i++) {
        u64 *pte = pte_for(t, va + i * 4096, 0);
        if (pte && (*pte & P_PRESENT)) return 0;
    }
    return 1;
}

static u64 find_free(struct task *t, u64 n) {        /* first fit in the mmap area */
    for (u64 va = UVIRT_MMAP_BASE; va + n * 4096 <= UVIRT_MMAP_END; ) {
        u64 blocked = 0;
        for (u64 i = 0; i < n; i++) {
            u64 *pte = pte_for(t, va + i * 4096, 0);
            if (pte && (*pte & P_PRESENT)) { blocked = va + (i + 1) * 4096; break; }
        }
        if (!blocked) return va;
        va = blocked;
    }
    return 0;
}

static void unmap_range(struct task *t, u64 va, u64 n) {
    int live = (t->cr3 == read_cr3());
    for (u64 i = 0; i < n; i++) {
        u64 *pte = pte_for(t, va + i * 4096, 0);
        if (!pte || !(*pte & P_PRESENT)) continue;
        frame_put(*pte & ~0xFFFULL);
        *pte = 0;
        if (live) invlpg(va + i * 4096);
        if (t->mapped_pages) t->mapped_pages--;
    }
}

static int mmap_range_ok(u64 va, u64 n) {
    u64 bytes = n * 4096;
    /* Use subtraction to avoid overflow: check that the range fits in the window
     * without computing va + bytes (which wraps for va near 2^64). */
    return !(va & 0xFFF) && n && n <= (UVIRT_MMAP_END - UVIRT_MMAP_BASE) / 4096 &&
           va >= UVIRT_MMAP_BASE && bytes <= UVIRT_MMAP_END - va;
}

static u64 do_mmap(struct task *me, u64 hint, u64 n, u64 prot) {
    if (!n || n > MAX_CALL_PAGES || me->mapped_pages + n > MAX_MAP_PAGES) return (u64)-1;
    u64 va;
    if (hint) {
        if (!mmap_range_ok(hint, n) || !range_free(me, hint, n)) return (u64)-1;
        va = hint;
    } else {
        va = find_free(me, n);
        if (!va) return (u64)-1;
    }
    for (u64 i = 0; i < n; i++) {
        u64 fr = frame_alloc();
        u64 *pte = fr ? pte_for(me, va + i * 4096, 1) : 0;
        if (!pte) {
            if (fr) frame_put(fr);
            unmap_range(me, va, i);
            return (u64)-1;
        }
        *pte = fr | P_PRESENT | P_USER | ((prot & PROT_WRITE) ? P_WRITE : 0);
        me->mapped_pages++;
    }
    return va;
}

static u64 do_munmap(struct task *me, u64 va, u64 n) {
    if (!mmap_range_ok(va, n)) return (u64)-1;
    unmap_range(me, va, n);
    return 0;
}

/* map the initrd read-only into a privileged task (the VFS server) */
static void do_initrd_map(struct task *me) {
    me->r.rax = (u64)-1;
    me->r.rdx = 0;
    if (!(me->caps & SPAWN_INITRD)) return;
    u64 first = (u64)initrd & ~0xFFFULL;
    u64 off = (u64)initrd - first;
    u64 n = (off + initrd_size + 4095) / 4096;
    if (!n || n > MAX_CALL_PAGES || me->mapped_pages + n > MAX_MAP_PAGES) return;
    u64 va = find_free(me, n);
    if (!va) return;
    for (u64 i = 0; i < n; i++) {
        u64 *pte = pte_for(me, va + i * 4096, 1);
        if (!pte) { unmap_range(me, va, i); return; }
        *pte = (first + i * 4096) | P_PRESENT | P_USER;     /* read-only, not from the pool */
        me->mapped_pages++;
    }
    me->r.rax = va + off;
    me->r.rdx = initrd_size;
}

/* ---- page grants (the bulk-data path of IPC) --------------------------- */
static int grant_valid(struct task *me, u64 va, u64 n, int write) {
    if (!n) return 1;
    if (n > MAX_GRANT_PAGES || !mmap_range_ok(va, n)) return 0;
    for (u64 i = 0; i < n; i++) {
        u64 *pte = pte_for(me, va + i * 4096, 0);
        if (!pte || !(*pte & P_PRESENT)) return 0;
        if (write && !(*pte & P_WRITE)) return 0;
    }
    return 1;
}

/* map the sender's pages into the receiver's window; returns pages mapped (0 = none) */
static u64 map_grant(struct task *from, struct task *to, u64 gva, u64 gn, u64 gw) {
    if (!gn || !to->w_n) {
        return 0;
    }
    u64 n = gn < to->w_n ? gn : to->w_n;
    u64 wva = to->w_va;
    if (!mmap_range_ok(wva, n)) {
        kputs("[map_grant] mmap_range_ok failed wva="); khex(wva); kputs(" n="); kdec(n); kputc('\n');
        return 0;
    }
    if (to->mapped_pages + n > MAX_MAP_PAGES) {
        kputs("[map_grant] too many pages mapped="); kdec(to->mapped_pages); kputs(" n="); kdec(n); kputc('\n');
        return 0;
    }
    /* Unmap any existing pages at the window address to make room for the grant */
    unmap_range(to, wva, n);
    for (u64 i = 0; i < n; i++) {
        u64 *src = pte_for(from, gva + i * 4096, 0);
        if (!src) {
            kputs("[map_grant] src pte_for failed i="); kdec(i); kputc('\n');
            unmap_range(to, wva, i); return 0;
        }
        u64 fr = *src & ~0xFFFULL;
        u64 *dst = pte_for(to, wva + i * 4096, 1);
        if (!dst) {
            kputs("[map_grant] dst pte_for failed i="); kdec(i); kputc('\n');
            unmap_range(to, wva, i); return 0;
        }
        if (!frame_get(fr)) {
            kputs("[map_grant] frame_get failed fr="); khex(fr); kputc('\n');
            unmap_range(to, wva, i); return 0;
        }
        *dst = fr | P_PRESENT | P_USER | ((gw && (*src & P_WRITE)) ? P_WRITE : 0);
        to->mapped_pages++;
    }
    return n;
}

/* ---- ELF64 loader ----------------------------------------------------- */
struct elf64_ehdr {
    u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff;
    u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf64_phdr { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; };
#define PT_LOAD 1
#define PF_W    2

/* An image may not be bigger than this. The frame pool is 32 MiB, so a bigger one could
 * never be loaded anyway; saying so here refuses a broken image as such instead of
 * leaving it to the allocator running out of frames. */
#define MAX_ELF_IMAGE (16ULL << 20)

static int load_elf(struct task *t, const u8 *f, u64 size, u64 *entry) {
    if (size < sizeof(struct elf64_ehdr)) return -1;
    const struct elf64_ehdr *eh = (const struct elf64_ehdr *)f;
    if (eh->ident[0] != 0x7F || eh->ident[1] != 'E' || eh->ident[2] != 'L' || eh->ident[3] != 'F' ||
        eh->ident[4] != 2 /* 64-bit */ || eh->ident[5] != 1 /* LE */ ||
        eh->type != 2 /* ET_EXEC */ || eh->machine != 62 /* x86-64 */ ||
        eh->phentsize != sizeof(struct elf64_phdr) || eh->phnum == 0 || eh->phnum > 16) return -1;
    if (eh->phoff > size || (u64)eh->phnum * sizeof(struct elf64_phdr) > size - eh->phoff) return -1;
    if (eh->entry < USER_MIN || eh->entry >= ELF_MAX) return -1;

    u64 image_bytes = 0;
    for (int i = 0; i < eh->phnum; i++) {
        const struct elf64_phdr *ph =
            (const struct elf64_phdr *)(f + eh->phoff + (u64)i * sizeof(struct elf64_phdr));
        if (ph->type != PT_LOAD || ph->memsz == 0) continue;
        if (ph->filesz > ph->memsz || ph->offset > size || ph->filesz > size - ph->offset) return -1;
        /* Explicit bounds, checked so that no sum can wrap: the segment has to start
         * inside the window and has to fit in what is left of it. "vaddr + memsz" wrapped
         * for a vaddr near 2^64 and let the segment through. */
        if (ph->vaddr < USER_MIN || ph->vaddr >= ELF_MAX) return -1;
        if (ph->memsz > ELF_MAX - ph->vaddr) return -1;          /* no overflow: vaddr is already < ELF_MAX */
        if (ph->memsz > MAX_ELF_IMAGE) return -1;
        image_bytes += ph->memsz;                                /* cannot overflow: 16 segments of 16 MiB */
        if (image_bytes > MAX_ELF_IMAGE) return -1;

        u64 start = ph->vaddr & ~0xFFFULL;
        u64 end = (ph->vaddr + ph->memsz + 0xFFF) & ~0xFFFULL;
        u64 file_end = ph->vaddr + ph->filesz;
        for (u64 va = start; va < end; va += 4096) {
            u64 *pte = pte_for(t, va, 1);
            if (!pte) return -1;
            if (!(*pte & P_PRESENT)) {                 /* fresh, zeroed, private frame */
                u64 fr = frame_alloc();
                if (!fr) return -1;
                *pte = fr | P_PRESENT | P_USER;
            }
            if (ph->flags & PF_W) *pte |= P_WRITE;     /* a page shared by two segments: W wins */
            u64 frame = *pte & ~0xFFFULL;
            u64 lo = va > ph->vaddr ? va : ph->vaddr;
            u64 hi = va + 4096 < file_end ? va + 4096 : file_end;
            for (u64 a = lo; a < hi; a++)
                *(u8 *)(frame + (a - va)) = f[ph->offset + (a - ph->vaddr)];
        }
    }
    *entry = eh->entry;
    return 0;
}

/* ---- starting tasks ----------------------------------------------------- */
#define CAP_MASK (SPAWN_IO | SPAWN_INITRD | SPAWN_PROCMGR | SPAWN_LINUX | SPAWN_BLK)

static void task_launch(struct task *t, int id, u64 entry, u64 rsp, u64 a0, u64 a1,
                        u64 flags, int priv) {
    t->r.rip = entry;
    t->r.cs = UCODE;
    t->r.ss = UDATA;
    t->r.rsp = rsp;
    t->caps = flags & CAP_MASK;
    /* IOPL=0: I/O permission bitmap in TSS controls port access.
     * SPAWN_IO now means "this task may use the ports allowed by the bitmap" (currently COM1 only). */
    t->r.rflags = 0x202;                               /* IF=1 (preemptible); IOPL=0 */
    *(u16 *)(t->fpu + 0) = 0x037F;                   /* default x87 control word */
    *(u32 *)(t->fpu + 24) = 0x1F80;                  /* default MXCSR: all SSE exceptions masked */
    t->r.rdi = a0;                                   /* first two arguments of _start() */
    t->r.rsi = a1;
    t->priv = priv;
    t->state = T_READY;
    kputs("[kernel] started "); kputs_name(t->name, 32);
    kputs(" id "); kputc((char)('0' + id / 10 % 10)); kputc((char)('0' + id % 10));
    kputs(" cr3 "); khex(t->cr3); kputs("\n");
}

static int free_slot(void) {
    for (int i = 0; i < MAX_TASKS; i++) if (tasks[i].state == T_FREE) return i;
    return -1;
}

/* kernel-side spawn from the initrd's bin/ directory: only used for the core servers */
static long spawn_elf(const char *name, u64 flags, u64 a0, u64 a1, int child_priv) {
    char path[40] = "bin/";
    int n = 4;
    for (int i = 0; name[i] && n < 39; i++) path[n++] = name[i];
    path[n] = 0;
    u64 size;
    const u8 *file = initrd_find(path, &size);
    if (!file) { kputs("[kernel] spawn: no such file: "); kputs_name(path, 40); kputs("\n"); return -1; }

    int id = free_slot();
    if (id < 0) { kputs("[kernel] spawn: task table full\n"); return -1; }

    struct task *t = &tasks[id];
    memset(t, 0, sizeof *t);
    for (int i = 0; i < 31 && name[i]; i++) t->name[i] = name[i];
    t->state = T_DEAD;                               /* so a failed spawn gets reaped */

    u64 entry;
    if (aspace_create(t) < 0 || load_elf(t, file, size, &entry) < 0) {
        kputs("[kernel] spawn: bad ELF or out of memory: "); kputs_name(name, 32); kputs("\n");
        return -1;
    }
    for (int i = 0; i < USTACK_PAGES; i++) {         /* private, writable stack */
        u64 *pte = pte_for(t, UVIRT_STACK_TOP - (u64)(i + 1) * 4096, 1);
        u64 fr = pte ? frame_alloc() : 0;
        if (!fr) { kputs("[kernel] spawn: out of memory\n"); return -1; }
        *pte = fr | P_PRESENT | P_WRITE | P_USER;
    }
    task_launch(t, id, entry, UVIRT_STACK_TOP - 8, a0, a1, flags, child_priv);
    return id;
}

/* a dead slot becomes reusable once its memory is gone AND every watcher has seen the death.
 * We free the address space here when the last watcher acknowledges, so we don't depend on
 * reap() which only runs when there are no runnable tasks. */
static void maybe_free_slot(int id) {
    struct task *t = &tasks[id];
    if (t->state == T_DEAD && !t->unacked) {
        if (t->cr3) aspace_free(t);
        t->state = T_FREE;
    }
}

/* give every frame and table of dead tasks back (never the one currently loaded in CR3) */
static void reap(void) {
    u64 now = read_cr3();
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == T_DEAD && t->cr3 != now) {
            aspace_free(t);
            maybe_free_slot(i);
        }
    }
}

/* hand the lowest pending death notice to watcher w */
static void deliver_death(struct task *w) {
    int b = __builtin_ctz(w->death_pending);
    w->death_pending &= ~(1u << b);
    w->r.rax = KERNEL_FROM; w->r.rdi = MSG_TASK_DIED; w->r.rsi = (u64)b; w->r.rdx = 0;
    w->r.r8 = 0; w->r.r9 = 0;
    w->state = T_READY;
    tasks[b].unacked--;
    maybe_free_slot(b);
}

/* tell the Linux server about a Linux task that procmgr just started */
static void deliver_lxnew(struct task *srv) {
    int c = __builtin_ctz(srv->lx_new_pending);
    srv->lx_new_pending &= ~(1u << c);
    srv->r.rax = KERNEL_FROM; srv->r.rdi = MSG_LX_NEWPROC; srv->r.rsi = (u64)c;
    srv->r.rdx = tasks[c].lx_brk;
    srv->r.r8 = 0; srv->r.r9 = 0;
    srv->state = T_READY;
}

/* hand the lowest pending client syscall to the Linux server */
static void deliver_lx(struct task *srv) {
    int c = __builtin_ctz(srv->lx_pending);
    srv->lx_pending &= ~(1u << c);
    srv->r.rax = KERNEL_FROM; srv->r.rdi = MSG_LX_SYSCALL; srv->r.rsi = (u64)c;
    srv->r.rdx = tasks[c].r.rax;                     /* the syscall number */
    srv->r.r8 = 0; srv->r.r9 = 0;
    srv->state = T_READY;
}

/* interrupts delivered to userspace drivers: irq number -> owning task id + 1 */
static int irq_owner[16];

/* VirtIO block device legacy ISR port (for IRQ acknowledgment) */
static u16 virtio_blk_isr_port = 0;
/* VirtIO block device modern ISR base (for hybrid/modern devices) */
static u64 virtio_blk_modern_isr_base = 0;

void virtio_blk_set_isr_port(u16 port) {
    virtio_blk_isr_port = port;
}

void virtio_blk_set_modern_isr_base(u64 base) {
    virtio_blk_modern_isr_base = base;
}

/* Acknowledge VirtIO block interrupt.
 * For hybrid devices (transitional with legacy queue setup + modern notify/ISR), use modern ISR.
 * Legacy ISR is used for pure legacy devices. */
static inline void virtio_blk_ack_interrupt(void) {
    if (virtio_blk_modern_isr_base) {
        /* Modern ISR: read 32-bit register to acknowledge (hybrid transitional and pure modern devices) */
        u32 isr = *(volatile u32 *)virtio_blk_modern_isr_base;
        kputs("[kernel] virtio_blk_ack_interrupt: modern ISR base="); khex(virtio_blk_modern_isr_base); kputs(" isr="); khex(isr); kputc('\n');
    } else if (virtio_blk_is_legacy && virtio_blk_isr_port) {
        /* Legacy ISR: read 8-bit port to acknowledge (pure legacy devices) */
        u8 isr = inb(virtio_blk_isr_port);
        kputs("[kernel] virtio_blk_ack_interrupt: legacy ISR port="); khex(virtio_blk_isr_port); kputs(" isr="); khex(isr); kputc('\n');
    }
}

static void pic_mask(int irq) {
    if (irq < 8) {
        outb(0x21, inb(0x21) | (u8)(1 << irq));
    } else if (irq < 16) {
        outb(0xA1, inb(0xA1) | (u8)(1 << (irq - 8)));
    }
}
static void pic_unmask(int irq) {
    if (irq < 8) {
        outb(0x21, inb(0x21) & (u8)~(1 << irq));
    } else if (irq < 16) {
        outb(0xA1, inb(0xA1) & (u8)~(1 << (irq - 8)));
        /* Slave PIC interrupts cascade through master IRQ 2 */
        outb(0x21, inb(0x21) & (u8)~(1 << 2));
    }
}

static void deliver_irq(struct task *t) {
    int irq = __builtin_ctz(t->irq_pending);
    t->irq_pending &= ~(1u << irq);
    t->r.rax = KERNEL_FROM; t->r.rdi = MSG_IRQ; t->r.rsi = (u64)irq; t->r.rdx = 0;
    t->r.r8 = 0; t->r.r9 = 0;
    t->state = T_READY;
}

/* ---- time: a 100 Hz tick from the PIT, wall clock from the RTC at boot ----------------------- */
#define HZ      100
#define QUANTUM 3                                    /* time slice in ticks (30 ms) */
static u64 ticks;
static u64 boot_epoch;                               /* seconds since 1970 (UTC) at boot */
static int slice;                                    /* ticks the running task has used */

static u64 mono_ns(void) { return ticks * (1000000000ULL / HZ); }

static void deliver_timer(struct task *t) {
    t->timer_pending = 0;
    t->r.rax = KERNEL_FROM; t->r.rdi = MSG_TIMER; t->r.rsi = 0; t->r.rdx = 0;
    t->r.r8 = 0; t->r.r9 = 0;
    t->state = T_READY;
}

static int have_timers(void) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].timer_deadline && tasks[i].state != T_DEAD && tasks[i].state != T_FREE) return 1;
    return 0;
}

static void timer_tick(void) {
    ticks++;
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (!t->timer_deadline || ticks < t->timer_deadline) continue;
        t->timer_deadline = 0;
        if (t->state == T_DEAD || t->state == T_FREE) continue;
        if (t->state == T_RECV && t->recv_from >= MAX_TASKS) {
            /* blocked in recv(any): deliver the timer message immediately */
            deliver_timer(t);
        } else if (t->state == T_SEND || (t->state == T_RECV && t->recv_from < MAX_TASKS)) {
            /* Task blocked in send/recv with timeout: fail with ETIMEDOUT (-110).
             * Do NOT set timer_pending: no timer message is delivered, so leaving
             * it set would cause a stale timer on the next recv(any). */
            t->r.rax = (u64)-110;
            t->state = T_READY;
        } else {
            /* running (or otherwise not blocked): mark pending, deliver on next recv(any) */
            t->timer_pending = 1;
        }
    }
}

static u8 cmos(u8 reg) { outb(0x70, reg); return inb(0x71); }

static u64 rtc_epoch(void) {                         /* the clock chip, assumed to hold UTC */
    u8 s, m, h, d, mo, y, s2, m2, h2, d2, mo2, y2;
    do {                                             /* read twice until stable (it may tick mid-read) */
        while (cmos(0x0A) & 0x80) {}                 /* update in progress */
        s = cmos(0x00); m = cmos(0x02); h = cmos(0x04); d = cmos(0x07); mo = cmos(0x08); y = cmos(0x09);
        while (cmos(0x0A) & 0x80) {}
        s2 = cmos(0x00); m2 = cmos(0x02); h2 = cmos(0x04); d2 = cmos(0x07); mo2 = cmos(0x08); y2 = cmos(0x09);
    } while (s != s2 || m != m2 || h != h2 || d != d2 || mo != mo2 || y != y2);
    u8 regb = cmos(0x0B);
    int pm = (regb & 2) ? 0 : (h & 0x80);
    h &= 0x7F;
    if (!(regb & 4)) {                               /* BCD */
        s = (u8)((s & 15) + (s >> 4) * 10); m = (u8)((m & 15) + (m >> 4) * 10);
        h = (u8)((h & 15) + (h >> 4) * 10); d = (u8)((d & 15) + (d >> 4) * 10);
        mo = (u8)((mo & 15) + (mo >> 4) * 10); y = (u8)((y & 15) + (y >> 4) * 10);
    }
    if (!(regb & 2)) h = (u8)((h % 12) + (pm ? 12 : 0)); /* 12-hour mode */
    long year = y >= 70 ? 1900 + y : 2000 + y;
    long yy = year - (mo <= 2);
    long era = (yy >= 0 ? yy : yy - 399) / 400;
    long yoe = yy - era * 400;
    long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    return (u64)days * 86400 + (u64)h * 3600 + (u64)m * 60 + s;
}

static void pit_init(void) {                         /* channel 0, rate generator, 1193182 / 11932 = 100 Hz */
    outb(0x43, 0x34);
    outb(0x40, 11932 & 0xFF);
    outb(0x40, 11932 >> 8);
}

static int have_irq_owner(void) {
    for (int i = 0; i < 16; i++) if (irq_owner[i]) return 1;
    return 0;
}

/* ---- scheduler + IPC -------------------------------------------------- */
static void schedule(void) {                         /* round-robin; may pick cur itself */
    for (;;) {
        for (int i = 1; i <= MAX_TASKS; i++) {
            int t = (cur + i) % MAX_TASKS;
            if (tasks[t].state == T_READY) {
                cur = t; slice = 0;
#ifdef SAND_DEBUG
                kputs("[sched] run "); kputs_name(tasks[t].name, 32);
                kputs(" id ");
                kputc((char)('0' + t / 10 % 10));
                kputc((char)('0' + t % 10));
                kputs("\n");
#endif
                return;
            }
        }
        if (have_irq_owner() || have_timers()) {   /* nothing to run: wait for an interrupt */
#ifdef SAND_DEBUG
            kputs("[sched] idle: sti hlt cli\n");
#endif
            if (read_cr3() != (u64)pml4) { write_cr3((u64)pml4); reap(); }   /* free dead tasks meanwhile */
            __asm__ volatile("sti; hlt; cli");       /* sti takes effect after the next instruction: no lost wakeup */
            continue;
        }
        break;
    }
    kputs("[kernel] no runnable tasks - shutting down\n");
    write_cr3((u64)pml4);                            /* leave the last task's tables */
    for (int i = 0; i < MAX_TASKS; i++)              /* tear everything down, then audit */
        if (tasks[i].state != T_FREE) tasks[i].state = T_DEAD;
    reap();
    kputs("[kernel] frames leaked: "); kdec(frames_in_use()); kputs("\n");
    halt();
}

static void task_die(int id) {
    struct task *d = &tasks[id];
    d->state = T_DEAD;
    d->watching = 0;
    for (int q = 0; q < 16; q++) if (irq_owner[q] == id + 1) irq_owner[q] = 0;
    if (d->lx_server) {
        tasks[d->lx_server - 1].lx_pending &= ~(1u << id);
        tasks[d->lx_server - 1].lx_new_pending &= ~(1u << id);
        /* Notify the Linux server that this Linux task has died, so it can
         * update its process table and wake up any waiters. The Linux server
         * is typically a watcher (via sys_watch), but if it's in T_RUNNING
         * the watcher loop skips it. We set death_pending here unconditionally;
         * the watcher loop may also set it (idempotent). deliver_death is NOT
         * called here to avoid double-delivery; the next sys_recv will deliver. */
        struct task *ls = &tasks[d->lx_server - 1];
        if (ls->state != T_DEAD && ls->state != T_FREE && ls->state != T_NEW) {
            ls->death_pending |= 1u << id;
            d->unacked++;
        }
    }
    while (d->death_pending) {                       /* notices this task will never read */
        int b = __builtin_ctz(d->death_pending);
        d->death_pending &= ~(1u << b);
        tasks[b].unacked--;
        maybe_free_slot(b);
    }
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == T_SEND && t->dest == (u64)id) {      /* senders blocked on it fail */
            t->r.rax = (u64)-1;
            t->state = T_READY;
        }
        if (t->state == T_NEW && t->creator == id)           /* its half-built children go too */
            t->state = T_DEAD;
    }
    for (int c = 0; c < MAX_TASKS; c++)                      /* a server's Linux clients die with it */
        if (c != id && tasks[c].lx_server == id + 1 &&
            tasks[c].state != T_DEAD && tasks[c].state != T_FREE) task_die(c);
    for (int w = 0; w < MAX_TASKS; w++) {                    /* tell the watchers */
        struct task *t = &tasks[w];
        if (w == id || !t->watching) continue;
        if (t->state != T_READY && t->state != T_SEND && t->state != T_RECV) continue;
        t->death_pending |= 1u << id;
        d->unacked++;
        if (t->state == T_RECV && t->recv_from >= MAX_TASKS) deliver_death(t);
    }
    /* Also notify the creator (parent) of the dead task, so it can wait for children
     * without needing SPAWN_WATCH capability. Only notify if the creator is not
     * already watching (which would deliver via the watcher loop above). */
    if (d->creator >= 0 && d->creator < MAX_TASKS && d->creator != id) {
        struct task *c = &tasks[d->creator];
        if (c->state != T_DEAD && c->state != T_FREE && c->state != T_NEW && !c->watching) {
            c->death_pending |= 1u << id;
            d->unacked++;
            if (c->state == T_RECV && c->recv_from >= MAX_TASKS) deliver_death(c);
        }
    }
}

static void deliver(struct task *to, int from, u64 tag, u64 a, u64 b,
                    u64 gva, u64 gn, u64 gw) {
    u64 n = map_grant(&tasks[from], to, gva, gn, gw);
    to->r.rax = (u64)from; to->r.rdi = tag; to->r.rsi = a; to->r.rdx = b;
    to->r.r8 = n ? to->w_va : 0;
    to->r.r9 = n;
    to->state = T_READY;
}

/* Synchronous rendezvous IPC, optionally carrying a page grant. */
static void sys_send(struct task *me, struct regs *f) {
    u64 dest = f->rdi, tag = f->rsi, a = f->rdx, b = f->r10;
    u64 gva = f->r8, gn = f->r9 & 0xFFFFFFFFULL, gw = (f->r9 & GRANT_WRITE) ? 1 : 0;
    if (dest == NS_TASK && tag == NS_REGISTER) {
        /* Registering a name is a capability, not ambient authority: a task may only claim
         * its own program name (the name its creator gave it at spawn). The core service
         * names are bound by init to the servers it starts, so they can never be claimed
         * here. Refuse instead of blocking, and never let init see a forged claim. */
        union { u64 w[2]; char c[16]; } claim = { { a, b } }, own = { { 0, 0 } };
        /* the same 16-byte form the userspace pack_name() uses: names are compared as their
         * packed bytes, so a claim is exactly the packed form of the task's program name */
        for (int i = 0; i < 16 && me->name[i]; i++) own.c[i] = me->name[i];
        if (claim.w[0] != own.w[0] || claim.w[1] != own.w[1]) {
            me->r.rax = (u64)-1;
            return;
        }
    }
    if (dest >= MAX_TASKS || tasks[dest].state == T_DEAD || tasks[dest].state == T_FREE ||
        tasks[dest].state == T_NEW || tasks[dest].state == T_LXWAIT ||
        !grant_valid(me, gva, gn, (int)gw)) {
        me->r.rax = (u64)-1;
        return;
    }
    me->r.rax = 0;
    if (tasks[dest].state == T_RECV &&
        (tasks[dest].recv_from >= MAX_TASKS || tasks[dest].recv_from == (u64)cur)) {
        deliver(&tasks[dest], cur, tag, a, b, gva, gn, gw);
    } else {
        me->state = T_SEND;
        me->dest = dest; me->tag = tag; me->a = a; me->b = b;
        me->g_va = gva; me->g_n = gn; me->g_write = gw;
#ifdef SAND_DEBUG
        kputs("[send] "); kputs_name(me->name, 32);
        kputs(" -> T_SEND to "); kdec(dest);
        kputs(" tag "); kdec(tag); kputs("\n");
#endif
        schedule();
    }
}

static void sys_recv(struct task *me, struct regs *f) {
    me->w_va = f->rdi;
    me->w_n = f->rsi;
    me->recv_from = f->rdx;
    int any = f->rdx >= MAX_TASKS;
    if (any && me->timer_pending) { deliver_timer(me); return; }
    if (any && me->irq_pending) { deliver_irq(me); return; }
    if (any && me->lx_new_pending) { deliver_lxnew(me); return; }
    if (any && me->lx_pending) { deliver_lx(me); return; }
    if (any && me->death_pending) { deliver_death(me); return; }
    for (int s = 0; s < MAX_TASKS; s++) {
        struct task *t = &tasks[s];
        if (t->state == T_SEND && t->dest == (u64)cur && (any || (u64)s == f->rdx)) {
            deliver(me, s, t->tag, t->a, t->b, t->g_va, t->g_n, t->g_write);
            t->state = T_READY;
            return;
        }
    }
    me->state = T_RECV;
#ifdef SAND_DEBUG
    kputs("[recv] "); kputs_name(me->name, 32);
    kputs(" -> T_RECV from "); kdec(f->rdx); kputs("\n");
#endif
    schedule();
}

/* Non-blocking reply (L4-style): only delivers if dest is in T_RECV waiting for
 * this sender. Returns 0 on success, -1 if dest not ready. Does not block.
 * This prevents servers from freezing when a client sends a request and never
 * receives the reply (SECURITY.md S1). */
static void sys_reply(struct task *me, struct regs *f) {
    u64 dest = f->rdi, tag = f->rsi, a = f->rdx, b = f->r10;
    u64 gva = f->r8, gn = f->r9 & 0xFFFFFFFFULL, gw = (f->r9 & GRANT_WRITE) ? 1 : 0;
    if (dest >= MAX_TASKS || tasks[dest].state == T_DEAD || tasks[dest].state == T_FREE ||
        tasks[dest].state == T_NEW || tasks[dest].state == T_LXWAIT ||
        !grant_valid(me, gva, gn, (int)gw)) {
        me->r.rax = (u64)-1;
        return;
    }
    me->r.rax = 0;
    if (tasks[dest].state == T_RECV &&
        (tasks[dest].recv_from >= MAX_TASKS || tasks[dest].recv_from == (u64)cur)) {
        deliver(&tasks[dest], cur, tag, a, b, gva, gn, gw);
    } else {
        me->r.rax = (u64)-1;  /* destination not ready to receive */
    }
}

/* Send with timeout: if timeout_ns != 0 (passed in upper 32 bits of r9) and
 * the send would block, set a timer and go to T_SEND. If timer expires before
 * the destination receives, fail with -ETIMEDOUT (-110). */
static void sys_send_to(struct task *me, struct regs *f) {
    u64 dest = f->rdi, tag = f->rsi, a = f->rdx, b = f->r10;
    u64 gva = f->r8, gn = f->r9 & 0xFFFFFFFFULL, gw = (f->r9 & GRANT_WRITE) ? 1 : 0;
    u64 timeout_ns = (f->r9 >> 32) & 0xFFFFFFFFULL;
    if (dest >= MAX_TASKS || tasks[dest].state == T_DEAD || tasks[dest].state == T_FREE ||
        tasks[dest].state == T_NEW || tasks[dest].state == T_LXWAIT ||
        !grant_valid(me, gva, gn, (int)gw)) {
        me->r.rax = (u64)-1;
        return;
    }
    me->r.rax = 0;
    if (tasks[dest].state == T_RECV &&
        (tasks[dest].recv_from >= MAX_TASKS || tasks[dest].recv_from == (u64)cur)) {
        deliver(&tasks[dest], cur, tag, a, b, gva, gn, gw);
    } else {
        if (timeout_ns) {
            u64 ns_per_tick = 1000000000ULL / HZ;
            me->timer_deadline = ticks + (timeout_ns + ns_per_tick - 1) / ns_per_tick;
            me->timer_pending = 0;
        }
        me->state = T_SEND;
        me->dest = dest; me->tag = tag; me->a = a; me->b = b;
        me->g_va = gva; me->g_n = gn; me->g_write = gw;
        schedule();
    }
}

/* Recv with timeout: if timeout_ns != 0 (passed in r10) and no message is
 * available, set a timer and go to T_RECV. If timer expires before a message
 * arrives, fail with -ETIMEDOUT (-110). */
static void sys_recv_to(struct task *me, struct regs *f) {
    me->w_va = f->rdi;
    me->w_n = f->rsi;
    me->recv_from = f->rdx;
    u64 timeout_ns = f->r10;  /* passed in r10 by wrapper */
    int any = f->rdx >= MAX_TASKS;
    if (any && me->timer_pending) { deliver_timer(me); return; }
    if (any && me->irq_pending) { deliver_irq(me); return; }
    if (any && me->lx_new_pending) { deliver_lxnew(me); return; }
    if (any && me->lx_pending) { deliver_lx(me); return; }
    if (any && me->death_pending) { deliver_death(me); return; }
    for (int s = 0; s < MAX_TASKS; s++) {
        struct task *t = &tasks[s];
        if (t->state == T_SEND && t->dest == (u64)cur && (any || (u64)s == f->rdx)) {
            deliver(me, s, t->tag, t->a, t->b, t->g_va, t->g_n, t->g_write);
            t->state = T_READY;
            return;
        }
    }
    if (timeout_ns) {
        u64 ns_per_tick = 1000000000ULL / HZ;
        me->timer_deadline = ticks + (timeout_ns + ns_per_tick - 1) / ns_per_tick;
        me->timer_pending = 0;
    }
    me->state = T_RECV;
#ifdef SAND_DEBUG
    kputs("[recv] "); kputs_name(me->name, 32);
    kputs(" -> T_RECV from "); kdec(f->rdx); kputs("\n");
#endif
    schedule();
}

/* copy a NUL-terminated string out of a task's memory; 0 on success */
static int copy_user_str(struct task *t, u64 uva, char *out, int max) {
    for (int i = 0; i < max; i++) {
        u64 pa = user_translate(t, uva + (u64)i);
        if (!pa) return -1;
        out[i] = *(const char *)pa;
        if (!out[i]) return 0;
    }
    return -1;
}

static void sys_spawn(struct task *me, struct regs *f) {   /* bootstrap path: only init */
    char name[32];
    me->r.rax = (u64)-1;
    if (!me->priv) { kputs("[kernel] spawn: denied for "); kputs_name(me->name, 32); kputs("\n"); return; }
    if (copy_user_str(me, f->rdi, name, 32) < 0) return;
    me->r.rax = (u64)spawn_elf(name, f->rsi, f->rdx, f->r10, 0);
}

/* ---- building tasks from userspace (process manager) -------------------- */
/* The "creator" field tracks who gets death notifications (the requester).
 * The task is built by procmgr (SPAWN_PROCMGR), so owned_new allows any
 * SPAWN_PROCMGR caller to operate on a T_NEW task. */
static struct task *owned_new(struct task *me, u64 tid) {
    if (!(me->caps & SPAWN_PROCMGR) || tid >= MAX_TASKS) return 0;
    struct task *t = &tasks[tid];
    return (t->state == T_NEW) ? t : 0;
}

static void sys_task_create(struct task *me, struct regs *f) {
    char name[32];
    me->r.rax = (u64)-1;
    if (!(me->caps & SPAWN_PROCMGR) || copy_user_str(me, f->rdi, name, 32) < 0) return;
    int id = free_slot();
    if (id < 0) return;
    struct task *t = &tasks[id];
    memset(t, 0, sizeof *t);
    for (int i = 0; i < 31 && name[i]; i++) t->name[i] = name[i];
    /* Allow procmgr to specify the original requester as the creator (for death notifications).
     * f->rsi = creator task ID, or 0 to use the caller (procmgr). */
    u64 creator = f->rsi;
    t->creator = (creator < (u64)MAX_TASKS && tasks[creator].state != T_FREE && tasks[creator].state != T_DEAD)
                 ? (int)creator : cur;
    t->state = T_NEW;
    if (aspace_create(t) < 0) { t->state = T_DEAD; return; }
    me->r.rax = (u64)id;
}

static int task_map_range_ok(u64 dst, u64 n) {
    if (dst & 0xFFF || !n || n > MAX_GRANT_PAGES) return 0;
    u64 bytes = n * 4096;
    /* The end of the range is worked out by subtraction: "dst + bytes" wrapped for a dst
     * near 2^64 and made a destination outside every window look like a legal one. */
    int code  = dst >= UVIRT_CODE_BASE && dst <= ELF_MAX && bytes <= ELF_MAX - dst;
    int stack = dst >= UVIRT_STACK_TOP - USTACK_PAGES * 4096ULL && dst <= UVIRT_STACK_TOP &&
                bytes <= UVIRT_STACK_TOP - dst;
    return code || stack;
}

static void sys_task_map(struct task *me, struct regs *f) {
    u64 dst = f->rsi, src = f->rdx, n = f->r10, prot = f->r8;
    me->r.rax = (u64)-1;
    struct task *t = owned_new(me, f->rdi);
    if (!t || !task_map_range_ok(dst, n) || !grant_valid(me, src, n, 0) || !range_free(t, dst, n))
        return;
    for (u64 i = 0; i < n; i++) {
        u64 *sp = pte_for(me, src + i * 4096, 0);
        u64 fr = *sp & ~0xFFFULL;
        u64 *dp = pte_for(t, dst + i * 4096, 1);
        if (!dp || !frame_get(fr)) { unmap_range(t, dst, i); return; }
        *dp = fr | P_PRESENT | P_USER | ((prot & PROT_WRITE) ? P_WRITE : 0);
    }
    me->r.rax = 0;
}

static void sys_task_start(struct task *me, struct regs *f) {
    u64 entry = f->rsi, rsp = f->rdx, flags = f->r9;
    me->r.rax = (u64)-1;
    struct task *t = owned_new(me, f->rdi);
    if (!t || !user_translate(t, entry) || !user_translate(t, rsp - 8)) return;
    if ((flags & CAP_MASK) && !me->priv) return;      /* only init may hand out capabilities */
    u64 srv1 = (flags >> 8) & 0xFF;                   /* run under a personality server? */
    u64 a0 = f->r10, a1 = f->r8;
    if (srv1) {
        u64 s = srv1 - 1;
        if (s >= MAX_TASKS || !(tasks[s].caps & SPAWN_LINUX) ||
            (tasks[s].state != T_READY && tasks[s].state != T_SEND && tasks[s].state != T_RECV)) return;
        t->lx_server = (int)srv1;
        t->lx_brk = a1;                               /* for a Linux task, arg1 is the end of its image */
        a0 = a1 = 0;
    }
    task_launch(t, (int)f->rdi, entry, rsp, a0, a1, flags & CAP_MASK, 0);
    if (srv1) {                                       /* the server learns of it before the first syscall */
        struct task *srv = &tasks[srv1 - 1];
        srv->lx_new_pending |= 1u << f->rdi;
        if (srv->state == T_RECV && srv->recv_from >= MAX_TASKS) deliver_lxnew(srv);
    }
    me->r.rax = 0;
}

static void sys_task_destroy(struct task *me, struct regs *f) {
    struct task *t = owned_new(me, f->rdi);
    me->r.rax = (u64)-1;
    if (!t) return;
    /* If the task was started (state != T_NEW), use task_die to properly notify
     * the creator and any watchers. For T_NEW tasks (failed spawns), free silently. */
    if (t->state != T_NEW) {
        task_die(t - tasks);
    } else if (t->unacked == 0) {
        if (t->cr3) aspace_free(t);
        t->state = T_FREE;
    } else {
        t->state = T_DEAD;
    }
    me->r.rax = 0;
}

/* ---- Linux personality support (server-only calls) ---------------------- */
static struct task *lx_client(struct task *me, u64 tid) {
    if (!(me->caps & SPAWN_LINUX) || tid >= MAX_TASKS) return 0;
    struct task *c = &tasks[tid];
    return (c->lx_server == cur + 1 && c->state == T_LXWAIT) ? c : 0;
}

static int put_user64(struct task *t, u64 va, u64 v) {
    u64 pa = user_translate(t, va);
    u64 *pte = pa ? pte_for(t, va, 0) : 0;
    if (!pte || !(*pte & P_WRITE) || (va & 7)) return -1;
    *(u64 *)pa = v;
    return 0;
}

static void sys_lx_getregs(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c) return;
    const u64 v[10] = { c->r.rax, c->r.rdi, c->r.rsi, c->r.rdx, c->r.r10, c->r.r8, c->r.r9,
                        c->r.rip, c->r.rsp, c->r.rflags };
    for (int i = 0; i < 10; i++) if (put_user64(me, f->rsi + (u64)i * 8, v[i]) < 0) return;
    me->r.rax = 0;
}

static int get_user64(struct task *t, u64 va, u64 *out) {
    u64 pa = user_translate(t, va);
    u64 *pte = pa ? pte_for(t, va, 0) : 0;
    if (!pte || (va & 7)) return -1;
    *out = *(u64 *)pa;
    return 0;
}

static void sys_lx_setregs(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c) return;
    u64 v[10];
    for (int i = 0; i < 10; i++) if (get_user64(me, f->rsi + (u64)i * 8, &v[i]) < 0) return;
    c->r.rax = v[0];
    c->r.rdi = v[1];
    c->r.rsi = v[2];
    c->r.rdx = v[3];
    c->r.r10 = v[4];
    c->r.r8 = v[5];
    c->r.r9 = v[6];
    c->r.rip = v[7];
    c->r.rsp = v[8];
    c->r.rflags = v[9];
    me->r.rax = 0;
}

static void sys_lx_copy(struct task *me, struct regs *f) {
    u64 cva = f->rsi, sva = f->rdx, len = f->r10, to_client = f->r8;
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c || len > 65536) return;
    u64 done = 0;
    while (done < len) {
        u64 cpa = user_translate(c, cva + done), spa = user_translate(me, sva + done);
        if (!cpa || !spa) return;
        u64 *cpte = pte_for(c, cva + done, 0), *spte = pte_for(me, sva + done, 0);
        if (to_client ? !(*cpte & P_WRITE) : !(*spte & P_WRITE)) return;   /* no writes to read-only pages */
        u64 chunk = len - done;
        if (chunk > 4096 - (cpa & 0xFFF)) chunk = 4096 - (cpa & 0xFFF);
        if (chunk > 4096 - (spa & 0xFFF)) chunk = 4096 - (spa & 0xFFF);
        if (to_client) memcpy((void *)cpa, (const void *)spa, chunk);
        else           memcpy((void *)spa, (const void *)cpa, chunk);
        done += chunk;
    }
    me->r.rax = done;
}

static void sys_lx_reply(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c) return;
    c->r.rax = f->rsi;
    c->state = T_READY;
    me->r.rax = 0;
}

static int lx_range_ok(u64 va, u64 n) {
    u64 end = va + n * 4096;
    return !(va & 0xFFF) && n && n <= MAX_LX_PAGES && va >= USER_MIN && end > va && end <= UVIRT_MMAP_END;
}

static void sys_lx_map(struct task *me, struct regs *f) {
    u64 dst = f->rsi, src = f->rdx, n = f->r10, prot = f->r8;
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c || !lx_range_ok(dst, n) || !mmap_range_ok(src, n) || c->mapped_pages + n > MAX_LX_PAGES) return;
    for (u64 i = 0; i < n; i++) {                    /* the server must really own the source */
        u64 *sp = pte_for(me, src + i * 4096, 0);
        if (!sp || !(*sp & P_PRESENT)) return;
    }
    if (!range_free(c, dst, n)) return;
    for (u64 i = 0; i < n; i++) {
        u64 *sp = pte_for(me, src + i * 4096, 0);
        u64 fr = *sp & ~0xFFFULL;
        u64 *dp = pte_for(c, dst + i * 4096, 1);
        if (!dp || !frame_get(fr)) { unmap_range(c, dst, i); return; }
        *dp = fr | P_PRESENT | P_USER | ((prot & PROT_WRITE) ? P_WRITE : 0);
        c->mapped_pages++;
    }
    me->r.rax = 0;
}

static void sys_lx_unmap(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c || !lx_range_ok(f->rsi, f->rdx)) return;
    unmap_range(c, f->rsi, f->rdx);
    me->r.rax = 0;
}

static void sys_lx_setfs(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c || f->rsi >= 0x0000800000000000ULL) return;      /* canonical user addresses only */
    c->fs_base = f->rsi;
    me->r.rax = 0;
}

static void sys_lx_kill(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    if (!(me->caps & SPAWN_LINUX) || f->rdi >= MAX_TASKS) return;
    struct task *c = &tasks[f->rdi];
    if (c->lx_server != cur + 1 || c->state == T_DEAD || c->state == T_FREE) return;
    task_die((int)f->rdi);
    me->r.rax = 0;
}

static void sys_clock(struct task *me, struct regs *f) {
    me->r.rax = f->rdi == 0 ? boot_epoch * 1000000000ULL + mono_ns() : mono_ns();
}

static void sys_timer_set(struct task *me, struct regs *f) {
    u64 per = 1000000000ULL / HZ;
    me->r.rax = 0;
    if (!f->rdi) { me->timer_deadline = 0; return; }
    u64 dl = (f->rdi + per - 1) / per;
    if (dl <= ticks) { me->timer_deadline = 0; me->timer_pending = 1; }     /* already due */
    else me->timer_deadline = dl;
}

static void sys_irq_register(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    u32 irq = (u32)f->rdi;
    if (!(me->caps & SPAWN_IO) || irq >= 16 || irq_owner[irq]) return;
    irq_owner[irq] = cur + 1;
    pic_unmask((int)irq);
    me->r.rax = 0;
}

static void sys_irq_ack(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    if (f->rdi >= 16 || irq_owner[f->rdi] != cur + 1) return;
    pic_unmask((int)f->rdi);
    me->r.rax = 0;
}

/* map physical device memory into caller's virtual address space (SPAWN_IO only) */
static void sys_map_phys(struct task *me, struct regs *f) {
    u64 phys = f->rdi;
    u64 va_hint = f->rsi;
    u64 n = f->rdx;
    u64 prot = f->r10;
    me->r.rax = (u64)-1;
    if (!(me->caps & SPAWN_IO)) return;                  /* only device drivers */
    if (!n || n > MAX_CALL_PAGES || me->mapped_pages + n > MAX_MAP_PAGES) return;
    if (!mmap_range_ok(va_hint, n)) va_hint = 0;         /* ignore bad hints */
    u64 va = va_hint ? va_hint : find_free(me, n);
    if (!va) return;
    for (u64 i = 0; i < n; i++) {
        u64 *pte = pte_for(me, va + i * 4096, 1);
        if (!pte) { unmap_range(me, va, i); return; }
        *pte = (phys + i * 4096) | P_PRESENT | P_USER | ((prot & PROT_WRITE) ? P_WRITE : 0);
        me->mapped_pages++;
    }
    me->r.rax = va;
}

/* block device I/O syscalls (SPAWN_BLK only) */
extern int virtio_blk_read(u64 sector, void *buf, u32 sectors);
extern int virtio_blk_write(u64 sector, const void *buf, u32 sectors);
extern int virtio_blk_flush(void);
extern int virtio_blk_identify(u64 *capacity, u32 *blk_size);

/* Validate a single-page user buffer for block I/O: in user range, present,
 * user, and the whole transfer fits within one page (no page crossing).
 * When need_write is set the buffer must also be writable (the kernel writes
 * into it: BLK_READ and BLK_IDENTIFY). For BLK_WRITE the kernel only reads
 * the buffer, so P_WRITE is not required. Returns the physical address on
 * success, 0 on failure. */
static u64 blk_buf_phys(struct task *me, u64 va, u64 len, int need_write) {
    if (va < USER_MIN || va >= USER_MAX) return 0;
    if ((va & 0xFFF) + len > 4096) return 0;        /* crosses a page boundary */
    u64 *pte = pte_for(me, va, 0);
    if (!pte || !(*pte & P_PRESENT) || !(*pte & P_USER)) return 0;  /* not mapped */
    if (need_write && !(*pte & P_WRITE)) return 0;  /* not writable */
    return (*pte & ~0xFFFULL) | (va & 0xFFF);
}

static void sys_blk_io(struct task *me, struct regs *f) {
    u64 syscall = f->rax;  /* original syscall number */
    me->r.rax = (u64)-1;   /* default: error */

    if (syscall == SYS_BLK_READ || syscall == SYS_BLK_WRITE) {
        u64 sector = f->rdi;
        void *buf = (void *)f->rsi;
        u32 sectors = (u32)f->rdx;
        if (sectors < 1 || sectors > 8) {           /* EINVAL: sector count out of range */
            me->r.rax = (u64)-22; return;
        }
        u64 len = (u64)sectors * 512;
        u64 buf_phys = blk_buf_phys(me, (u64)buf, len, syscall == SYS_BLK_READ);
        if (!buf_phys) {                            /* EFAULT or EINVAL */
            me->r.rax = (u64)-14; return;
        }
        int ret = (syscall == SYS_BLK_READ)
            ? virtio_blk_read(sector, (void *)buf_phys, sectors)
            : virtio_blk_write(sector, (const void *)buf_phys, sectors);
        me->r.rax = ret >= 0 ? (u64)ret * 512 : (u64)-5;  /* EIO */
    } else if (syscall == SYS_BLK_FLUSH) {
        int ret = virtio_blk_flush();
        me->r.rax = ret == 0 ? 0 : (u64)-5;  /* EIO */
    } else if (syscall == SYS_BLK_IDENTIFY) {
        struct blk_identify *id = (struct blk_identify *)f->rdi;
        u64 id_va = (u64)id;
        if ((id_va & 0xFFF) + sizeof(struct blk_identify) > 4096) {  /* EINVAL: crosses page */
            me->r.rax = (u64)-22; return;
        }
        if (!blk_buf_phys(me, id_va, sizeof(struct blk_identify), 1)) {  /* EFAULT/EINVAL: bad struct pointer */
            me->r.rax = (u64)-14; return;
        }
        u64 capacity;
        u32 blk_size;
        int ret = virtio_blk_identify(&capacity, &blk_size);
        if (ret == 0) {
            id->capacity = capacity;
            id->blk_size = blk_size;
            id->size_max = 0;  /* TODO: get from config */
            id->seg_max = 0;   /* TODO: get from config */
            me->r.rax = 0;
        } else {
            me->r.rax = (u64)-5;  /* EIO */
        }
    }
}

/* copy a Linux task's user memory into a new address space: writable pages are copied, read-only ones shared */
static int clone_user(struct task *p, struct task *c) {
    u64 *pml4_ = (u64 *)p->cr3;
    if (!(pml4_[0] & P_PRESENT)) return 0;
    u64 *pdpt = (u64 *)(pml4_[0] & ~0xFFFULL);
    for (u64 i = 1; (i << 30) < USER_MAX; i++) {          /* user space is only PDPT entry 1 ([1 GiB, 2 GiB)) */
        if (!(pdpt[i] & P_PRESENT)) continue;
        u64 *pdir = (u64 *)(pdpt[i] & ~0xFFFULL);
        for (u64 j = 0; j < 512; j++) {
            if (!(pdir[j] & P_PRESENT)) continue;
            if (pdir[j] & 0x80ULL) continue;               /* 2 MiB huge page, not a page table */
            u64 *pt = (u64 *)(pdir[j] & ~0xFFFULL);
            for (u64 l = 0; l < 512; l++) {
                if (!(pt[l] & P_PRESENT)) continue;
                u64 va = (i << 30) | (j << 21) | (l << 12);
                if (va >= USER_MAX) continue;                    /* only copy user-space pages; kernel/device mappings come from aspace_create */
                u64 fr = pt[l] & ~0xFFFULL, flags = pt[l] & 0xFFF;
                u64 *dp = pte_for(c, va, 1);
                if (!dp) return -1;
                if (flags & P_WRITE) {
                    u64 nf = frame_alloc();
                    if (!nf) return -1;
                    memcpy((void *)nf, (const void *)fr, 4096);
                    *dp = nf | flags;
                } else {
                    if (!frame_get(fr)) return -1;
                    *dp = fr | flags;
                }
            }
        }
    }
    return 0;
}

static void sys_lx_fork(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *p = lx_client(me, f->rdi);
    if (!p) return;
    u64 stack = f->rsi;
    if (stack && (stack < USER_MIN || stack >= USER_MAX)) return;
    int id = free_slot();
    if (id < 0) return;
    struct task *c = &tasks[id];
    memset(c, 0, sizeof *c);
    for (int i = 0; i < 32; i++) c->name[i] = p->name[i];
    c->lx_server = p->lx_server;
    c->fs_base = p->fs_base;
    c->mapped_pages = p->mapped_pages;
    c->creator = p->creator;                          /* inherit creator so death notifications reach the requester */
    memcpy(c->fpu, p->fpu, sizeof c->fpu);
    c->r = p->r;
    c->r.rax = 0;                                     /* fork() returns 0 in the child */
    if (stack) c->r.rsp = stack;
    c->state = T_DEAD;                                /* a failed fork is reaped */
    if (aspace_create(c) < 0 || clone_user(p, c) < 0) return;
    c->state = T_READY;
    me->r.rax = (u64)id;
    /* Do NOT notify the Linux server via MSG_LX_NEWPROC for forked children.
     * The Linux server handles fork by calling proc_clone itself in do_fork.
     * MSG_LX_NEWPROC is only for tasks started via procmgr (execve). */
}

static void sys_lx_exec(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *c = lx_client(me, f->rdi);
    if (!c || f->rsi >= MAX_TASKS) return;
    struct task *n = &tasks[f->rsi];
    u64 entry = f->rdx, rsp = f->r10;
    if (n->state != T_NEW || n->creator != cur || !user_translate(n, entry) || !user_translate(n, rsp - 8))
        return;
    u64 old = c->cr3;                                 /* swap address spaces: the old image goes with n */
    c->cr3 = n->cr3;
    n->cr3 = old;
    /* Properly terminate the old task so its slot is freed and creator notified */
    int old_id = n - tasks;
    task_die(old_id);
    memset(&c->r, 0, sizeof c->r);                    /* nothing of the old program survives in registers */
    c->r.rip = entry; c->r.cs = UCODE; c->r.ss = UDATA; c->r.rsp = rsp; c->r.rflags = 0x202;
    c->fs_base = 0;
    c->mapped_pages = 0;
    memset(c->fpu, 0, sizeof c->fpu);
    *(u16 *)(c->fpu + 0) = 0x037F;
    *(u32 *)(c->fpu + 24) = 0x1F80;
    for (int i = 0; i < 32; i++) c->name[i] = n->name[i];
    c->state = T_READY;                               /* execve does not return: the new image starts */
    me->r.rax = 0;
}

static void sys_task_give(struct task *me, struct regs *f) {
    me->r.rax = (u64)-1;
    struct task *t = owned_new(me, f->rdi);
    if (!t || f->rsi >= MAX_TASKS || !(tasks[f->rsi].caps & SPAWN_LINUX)) return;
    t->creator = (int)f->rsi;
    me->r.rax = 0;
}

/* a Linux task executed `syscall`: park it and hand the request to its server */
static void lx_forward(struct task *me) {
    struct task *srv = &tasks[me->lx_server - 1];
    if (srv->state != T_READY && srv->state != T_SEND && srv->state != T_RECV) {
        kputs("[kernel] Linux server gone, killing "); kputs_name(me->name, 32); kputs("\n");
        task_die(cur);
        schedule();
        return;
    }
    me->state = T_LXWAIT;
    srv->lx_pending |= 1u << cur;
    if (srv->state == T_RECV && srv->recv_from >= MAX_TASKS) deliver_lx(srv);
    schedule();
}

static struct regs *trap_dispatch(struct regs *f) {
    if (f->vec >= 0x20 && f->vec < 0x30) {           /* a hardware interrupt */
        int irq = (int)f->vec - 0x20;
        if (irq != 0) { kputs("[kernel] IRQ "); kdec(irq); kputs(" fired\n"); }
        int from_user = (f->cs & 3) == 3;
        if (from_user) tasks[cur].r = *f;            /* the interrupted program resumes from this copy */
        if (irq == 0) timer_tick();
        if (irq == 4 && irq_owner[4]) {              /* COM1: the console driver drains it */
            pic_mask(4);                             /* level-triggered: stay quiet until acknowledged */
            struct task *o = &tasks[irq_owner[4] - 1];
            o->irq_pending |= 1u << 4;
            if (o->state == T_RECV && o->recv_from >= MAX_TASKS) deliver_irq(o);
        }
        if (irq == 11) {                             /* VirtIO block: ack interrupt at device */
            virtio_blk_ack_interrupt();
            if (irq_owner[11]) {
                kputs("[kernel] IRQ 11 delivered to "); kputs_name(tasks[irq_owner[11] - 1].name, 32); kputs("\n");
                struct task *o = &tasks[irq_owner[11] - 1];
                o->irq_pending |= 1u << 11;
                pic_mask(11);                         /* level-triggered: stay quiet until acked */
                if (o->state == T_RECV && o->recv_from >= MAX_TASKS) deliver_irq(o);
            }
        }
        if (irq >= 8) outb(0xA0, 0x20);
        outb(0x20, 0x20);                            /* end of interrupt */
        if (!from_user) return f;                    /* we were idling in the kernel: carry on */
        if (irq == 0 && ++slice >= QUANTUM) {        /* time slice used up: let someone else run */
            slice = 0;
            schedule();
        }
        write_cr3(tasks[cur].cr3);
        wrmsr(0xC0000100, tasks[cur].fs_base);
        reap();
        return &tasks[cur].r;
    }

    if (f->vec == 0x81) {                            /* the `syscall` instruction */
        struct task *me = &tasks[cur];
        me->r = *f;
        if (me->lx_server) {
            lx_forward(me);
        } else {
            kputs("[kernel] task '"); kputs_name(me->name, 32); kputs("' used syscall: not a Linux task\n");
            task_die(cur);
            schedule();
        }
        write_cr3(tasks[cur].cr3);
        wrmsr(0xC0000100, tasks[cur].fs_base);
        reap();
        return &tasks[cur].r;
    }

    if (f->vec == 0x80 && tasks[cur].lx_server) {    /* Linux tasks only get `syscall` */
        kputs("[kernel] Linux task '"); kputs_name(tasks[cur].name, 32); kputs("' used int 0x80\n");
        task_die(cur);
        schedule();
        write_cr3(tasks[cur].cr3);
        wrmsr(0xC0000100, tasks[cur].fs_base);
        reap();
        return &tasks[cur].r;
    }

    if (f->vec == 0x80) {
        struct task *me = &tasks[cur];
        me->r = *f;
        switch (f->rax) {
        case SYS_SEND:   sys_send(me, f); break;
        case SYS_RECV:   sys_recv(me, f); break;
        case SYS_SPAWN:  sys_spawn(me, f); break;
        case SYS_MMAP:   me->r.rax = do_mmap(me, f->rdi, f->rsi, f->rdx); break;
        case SYS_MUNMAP: me->r.rax = do_munmap(me, f->rdi, f->rsi); break;
        case SYS_INITRD_MAP: do_initrd_map(me); break;
        case SYS_TASK_CREATE:  sys_task_create(me, f); break;
        case SYS_TASK_MAP:     sys_task_map(me, f); break;
        case SYS_TASK_START:   sys_task_start(me, f); break;
        case SYS_TASK_DESTROY: sys_task_destroy(me, f); break;
        case SYS_WATCH:        if (!(me->caps & SPAWN_WATCH)) { me->r.rax = (u64)-1; break; }
                         me->watching = 1; me->r.rax = 0; break;
        case SYS_LX_GETREGS:   sys_lx_getregs(me, f); break;
        case SYS_LX_SETREGS:   sys_lx_setregs(me, f); break;
        case SYS_LX_COPY:      sys_lx_copy(me, f); break;
        case SYS_LX_REPLY:     sys_lx_reply(me, f); break;
        case SYS_LX_MAP:       sys_lx_map(me, f); break;
        case SYS_LX_UNMAP:     sys_lx_unmap(me, f); break;
        case SYS_LX_SETFS:     sys_lx_setfs(me, f); break;
        case SYS_LX_KILL:      sys_lx_kill(me, f); break;
        case SYS_LX_FORK:      sys_lx_fork(me, f); break;
        case SYS_LX_EXEC:      sys_lx_exec(me, f); break;
        case SYS_TASK_GIVE:    sys_task_give(me, f); break;
        case SYS_CLOCK:        sys_clock(me, f); break;
        case SYS_TIMER_SET:    sys_timer_set(me, f); break;
        case SYS_IRQ_REGISTER: sys_irq_register(me, f); break;
        case SYS_IRQ_ACK:      sys_irq_ack(me, f); break;
        case SYS_MAP_PHYS:            sys_map_phys(me, f); break;
        case SYS_VIRTIO_BLK_BAR:      me->r.rax = virtio_blk_bar; break;
        case SYS_VIRTIO_BLK_LEGACY:   me->r.rax = virtio_blk_is_legacy; break;
        case SYS_BLK_READ:
        case SYS_BLK_WRITE:
        case SYS_BLK_FLUSH:
        case SYS_BLK_IDENTIFY:
            if (!(me->caps & SPAWN_BLK)) { me->r.rax = (u64)-1; break; }
            sys_blk_io(me, f);
            break;
        case SYS_REPLY:               sys_reply(me, f); break;
        case SYS_SEND_TO:      sys_send_to(me, f); break;
        case SYS_RECV_TO:      sys_recv_to(me, f); break;
        case SYS_EXIT:   task_die(cur); schedule(); break;
        default:         me->r.rax = (u64)-1; break;
        }
        write_cr3(tasks[cur].cr3);
        wrmsr(0xC0000100, tasks[cur].fs_base);
        reap();
        return &tasks[cur].r;
    }

    if ((f->cs & 3) == 3) {                          /* fault in user mode: kill the task */
        kputs("[kernel] task '"); kputs_name(tasks[cur].name, 32);
        kputs("' killed: vector "); khex(f->vec);
        kputs(" err "); khex(f->err);
        if (f->vec == 14) { kputs(" cr2 "); khex(read_cr2()); }
        kputs(" rip "); khex(f->rip); kputs("\n");
        task_die(cur);
        schedule();
        write_cr3(tasks[cur].cr3);
        wrmsr(0xC0000100, tasks[cur].fs_base);
        reap();
        return &tasks[cur].r;
    }

    kputs("[kernel] PANIC: exception "); khex(f->vec);
    kputs(" rip "); khex(f->rip);
    if (f->vec == 14) { kputs(" cr2 "); khex(read_cr2()); }
    kputs("\n");
    halt();
}

/* every entry from user mode saves that task's FPU/SSE state; every exit restores the next one's */
struct regs *trap_handler(struct regs *f) {
    if ((f->cs & 3) == 3) fxsave(tasks[cur].fpu);
    struct regs *next = trap_dispatch(f);
    if ((next->cs & 3) == 3) fxrstor(tasks[cur].fpu);
    return next;
}

extern void pci_init(void);
extern int virtio_blk_init(void);

void kmain(void) {
    serial_init();
    outb(0x20, 0x11); outb(0xA0, 0x11);              /* remap the PICs to vectors 0x20..0x2F ... */
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);
    outb(0x21, 0xFF); outb(0xA1, 0xFF);              /* ... and mask every line until a driver asks */
    kputs("[kernel] microkernel booting\n");
    interactive = cmdline_has("interactive");
    initrd_init();
    gdt_init();
    idt_init();
    pci_init();
    virtio_blk_init();
    kputs("[kernel] Unmasking IRQ 11\n");
    pic_unmask(11);                                 /* unmask VirtIO block IRQ on slave PIC */
    u8 m1 = inb(0x21);
    u8 m2 = inb(0xA1);
    kputs("[kernel] PIC masks after unmask: master="); khex(m1); kputs(" slave="); khex(m2); kputc('\n');
    {                                                /* turn on SSE (libc code uses it freely) */
        u64 cr0, cr4;
        __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
        cr0 = (cr0 & ~(1ULL << 2)) | (1ULL << 1);    /* clear EM, set MP */
        __asm__ volatile("mov %0,%%cr0" :: "r"(cr0));
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
        cr4 |= (1ULL << 9) | (1ULL << 10);           /* OSFXSR, OSXMMEXCPT */
        __asm__ volatile("mov %0,%%cr4" :: "r"(cr4));
    }
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1);        /* EFER.SCE: enable the syscall instruction */
    wrmsr(0xC0000081, (0x10ULL << 48) | (0x08ULL << 32));   /* STAR: kernel CS 0x08 (we return by iretq) */
    wrmsr(0xC0000082, (u64)isr_syscall_insn);        /* LSTAR */
    wrmsr(0xC0000084, 0x4700);                       /* SFMASK: clear IF, TF, DF, NT on entry */
    boot_epoch = rtc_epoch();
    pit_init();
    pic_unmask(0);                                   /* the timer: from here on user programs get preempted */
    long id = spawn_elf("init", SPAWN_WATCH, interactive ? 1 : 0, 0, 1); /* init is the only privileged task */
    if (id < 0) panic("cannot start init");
    cur = (int)id;
    write_cr3(tasks[cur].cr3);
    fxrstor(tasks[cur].fpu);
    kputs("[kernel] entering userspace\n");
    restore_and_iret(&tasks[cur].r);
}
