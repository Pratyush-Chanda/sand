/* kernel_internal.h - shared definitions for kernel modules */
#ifndef KERNEL_INTERNAL_H
#define KERNEL_INTERNAL_H

#include "abi.h"
#include <stddef.h>
#include <stdbool.h>

/* ---- libc-free helpers ---- */
static inline void *memset(void *d, int c, unsigned long n) { u8 *p = (u8 *)d; while (n--) *p++ = (u8)c; return d; }
static inline void *memcpy(void *d, const void *s, unsigned long n) { u8 *p = (u8 *)d; const u8 *q = (const u8 *)s; while (n--) *p++ = *q++; return d; }
static inline int memcmp(const void *a, const void *b, unsigned long n) {
    const u8 *p = (const u8 *)a, *q = (const u8 *)b; while (n--) { if (*p != *q) return *p - *q; p++; q++; } return 0;
}
static inline int strlen(const char *s) { int n = 0; while (*s++) n++; return n; }
static inline int strncmp(const char *a, const char *b, int n) {
    while (n-- && *a && *a == *b) { a++; b++; } return n < 0 ? 0 : (int)(*a - *b);
}

/* ---- x86 helpers ---- */
static inline void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline void outw(u16 p, u16 v) { __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }

/* ---- debug serial ---- */
/* These helpers are compiled out unless SAND_DEBUG is defined (make DEBUG=1).
 * Driver debug print sites (pci.c, virtio.c, virtio_blk.c) call them unconditionally,
 * so the no-op stubs below keep those call sites compiling in a non-debug build. */
#ifdef SAND_DEBUG
static inline void kputc(char c) {
    while (!(inb(0x3FD) & 0x20)) {}
    outb(0x3F8, (u8)c);
}
static inline void kputs(const char *s) { while (*s) kputc(*s++); }
static inline void khex(u64 v) {
    kputs("0x");
    for (int i = 60; i >= 0; i -= 4) kputc("0123456789abcdef"[(v >> i) & 15]);
}
static inline void kdec(u64 v) {
    char b[21]; int n = 0;
    do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) kputc(b[--n]);
}
#define print(...) do { kputs("["); kputs(__FILE__); kputs("] "); kputs(__VA_ARGS__); kputs("\n"); } while (0)
#else
static inline void kputc(char c) { (void)c; }
static inline void kputs(const char *s) { (void)s; }
static inline void khex(u64 v) { (void)v; }
static inline void kdec(u64 v) { (void)v; }
#define print(...) do { } while (0)
#endif

/* ---- physical frame allocator (forward declarations, defined in kernel.c) ---- */
extern u64 frame_alloc(void);
extern int frame_get(u64 pa);
extern void frame_put(u64 pa);
extern u64 frame_alloc_contiguous(int n);
extern void frame_free_contiguous(u64 pa, int n);

/* VirtIO block device BAR address (set by virtio_blk_init) */
extern u64 virtio_blk_bar;
extern int virtio_blk_is_legacy;

/* Set VirtIO block legacy ISR port for IRQ acknowledgment */
extern void virtio_blk_set_isr_port(u16 port);

/* Set VirtIO block modern ISR base for IRQ acknowledgment (hybrid/modern devices) */
extern void virtio_blk_set_modern_isr_base(u64 base);

/* Map physical region as uncacheable */
extern void map_uncached(u64 phys, u64 size);

#endif