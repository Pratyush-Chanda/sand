/* A Linux program with no libc: raw `syscall` instructions (x86-64 Linux ABI). */
static inline long sys6(long n, long a, long b, long c, long d, long e, long f) {
    register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
static void say(const char *s) { long n = 0; while (s[n]) n++; sys6(1, 1, (long)s, n, 0, 0, 0); }

void _start(void) {
    say("[raw] hello from a Linux binary\n");
    long pid = sys6(39, 0, 0, 0, 0, 0, 0);
    say(pid > 0 ? "[raw] getpid ok\n" : "[raw] getpid BAD\n");

    long b0 = sys6(12, 0, 0, 0, 0, 0, 0), b1 = sys6(12, b0 + 8192, 0, 0, 0, 0, 0);
    if (b1 == b0 + 8192) { *(volatile long *)(b0 + 4096) = 42; say(*(volatile long *)(b0 + 4096) == 42 ? "[raw] brk ok\n" : "[raw] brk BAD\n"); }
    else say("[raw] brk BAD\n");

    long m = sys6(9, 0, 3 * 4096, 3, 0x22, -1, 0);       /* mmap(RW, PRIVATE|ANONYMOUS) */
    if (m > 0) { volatile char *p = (volatile char *)m; p[3 * 4096 - 1] = 7; say(p[3 * 4096 - 1] == 7 && p[0] == 0 ? "[raw] mmap ok\n" : "[raw] mmap BAD\n"); }
    else say("[raw] mmap BAD\n");

    say(sys6(999, 0, 0, 0, 0, 0, 0) == -38 ? "[raw] unknown syscall -> ENOSYS ok\n" : "[raw] ENOSYS BAD\n");
    sys6(231, 0, 0, 0, 0, 0, 0);                         /* exit_group */
}
