#include "ulib.h"

void _start(void) {
    u64 console = (u64)ns_lookup("console"), math = (u64)ns_lookup("math");
    print16(console, "[B] starting\n");
    if (sys_mmap(0, 100000, PROT_WRITE) == -1)           /* over the per-call limit */
        print16(console, "[B] mmap big:-1\n");
    for (u64 i = 1; i <= 3; i++)
        report(console, 'B', i, '*', 7, call(math, MSG_MUL, i, 7));
    print16(console, "[B] poke kernel\n");
    volatile u64 *kernel_mem = (volatile u64 *)0x100000;
    u64 x = *kernel_mem;               /* must fault: kernel is supervisor-only */
    report(console, 'B', x, '?', 0, 0);
    sys_exit();
}
