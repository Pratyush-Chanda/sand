/* esc-test - regression test for S14 (unsanitised output).
 *
 * A program must not be able to drive the operator's terminal: the bytes a program sends
 * to the console, and a task name the kernel logs, may not contain control characters.
 * The console has to print them as '?' instead of passing them on.
 *
 * The console cannot be read back, so the assertions are made on the captured serial log
 * by `make check-esc`. This program sends the payloads and checks that the requests went
 * through. The build stages a copy of client-a under a name that carries an escape byte,
 * so that the kernel logs a task name that has to be filtered as well. */
#include "ulib.h"

static long console;
static int fails;

static void say(const char *s) { print16(console, s); }
static void check(const char *what, int ok) {
    if (ok) say("[esc] ok   ");
    else { say("[esc] FAIL "); fails++; }
    say(what); say("\n");
}

void _start(void) {
    console = ns_lookup("console");
    if (console < 0) sys_exit();
    long pm = ns_lookup("procmgr");
    if (pm < 0) { say("[esc] no procmgr\n"); sys_exit(); }

    /* the short inline form: an escape sequence that could paint the terminal red */
    {
        union { u64 w[2]; u8 c[16]; } u = { { 0, 0 } };
        const char *text = "A\x1b[31mB";
        int n = 0;
        while (text[n] && n < 16) { u.c[n] = (u8)text[n]; n++; }
        check("inline print", sys_send(console, MSG_PRINT, u.w[0], u.w[1]) >= 0);
    }

    /* the shared-page form: an escape sequence, a bell, a stray C1 byte and one piece of
     * well-formed UTF-8, which has to survive the filter unchanged */
    {
        static const u8 payload[] = {
            0xC3, 0xA9,                       /* "e" with an acute accent */
            'P', 0x1B, ']', '0', ';', 't',    /* an operating system command */
            0x07,                            /* bell */
            'Q', 0x9B, 'R'                   /* a stray C1 byte */
        };
        char *page = (char *)sys_mmap(0, 1, PROT_WRITE);
        if ((long)page == -1) { say("[esc] no page\n"); sys_exit(); }
        for (u64 i = 0; i < sizeof payload; i++) page[i] = payload[i];
        check("page print", sys_send_pages(console, MSG_PRINT_PAGE, sizeof payload, 0,
                                           (u64)page, 1, 0) >= 0);
        sys_munmap((u64)page, 1);
    }

    /* a task whose name carries an escape byte: the kernel logs that name, so it has to
     * be filtered there too */
    check("esc name spawn", pm_spawn(pm, "esc\x1b[31m", 0, 0) >= 0);

    if (fails) say("[esc] FAILED\n"); else say("[esc] all passed\n");
    sys_exit();
}
