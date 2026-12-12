#include "ulib.h"

void _start(void) {
    u64 console = (u64)ns_lookup("console"), math = (u64)ns_lookup("math");
    print16(console, "[A] starting\n");

    /* allocate a page, fill it, and hand it to the console read-only (zero-copy) */
    char *buf = (char *)sys_mmap(0, 1, PROT_WRITE);
    if ((long)buf != -1) {
        static const char text[] = "[A] hello from a shared page, no copy involved!\n";
        u64 n = sizeof text - 1;
        for (u64 i = 0; i < n; i++) buf[i] = text[i];
        sys_send_pages(console, MSG_PRINT_PAGE, n, 0, (u64)buf, 1, 0);
        sys_munmap((u64)buf, 1);
    }

    for (u64 i = 1; i <= 3; i++)
        report(console, 'A', i, '+', 10, call(math, MSG_ADD, i, 10));
    sys_exit();
}
