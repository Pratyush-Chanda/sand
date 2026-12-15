/* elf-test - regression test for S13 (oversized and out-of-range ELF segments).
 *
 * procmgr must refuse a malformed image because the segment is out of bounds, with
 * ENOEXEC (-8), not because a later allocation happened to fail (ENOMEM, -12), and it
 * must not load a segment whose vaddr lies outside the code window. The two broken
 * images are written by tools/mkbadelf.c and put in /bin by the build; the same loader
 * is used for /linux images and for execve(). */
#include "ulib.h"

#define ENOEXEC (-8)

static long console;
static int fails;

static void say(const char *s) { print16(console, s); }
static void say_num(long v) {
    char buf[24], *p = buf;
    if (v < 0) { *p++ = '-'; v = -v; }
    p = put_u64(p, (u64)v);
    *p = 0;
    say(buf);
}
static void check(const char *what, int ok) {
    if (ok) say("[elf] ok   ");
    else { say("[elf] FAIL "); fails++; }
    say(what); say("\n");
}
static void check_num(const char *what, long got, long want) {
    if (got == want) say("[elf] ok   ");
    else { say("[elf] FAIL "); fails++; }
    say(what); say(" got="); say_num(got); say(" want="); say_num(want); say("\n");
}

void _start(void) {
    console = ns_lookup("console");
    if (console < 0) sys_exit();
    long pm = ns_lookup("procmgr");
    if (pm < 0) { say("[elf] no procmgr\n"); sys_exit(); }

    /* a segment far bigger than any image this system holds: it has to be refused as a
     * bad image (ENOEXEC), not left to fail later when the memory cannot be found */
    check_num("big seg", pm_spawn(pm, "bad-big", 0, 0), ENOEXEC);
    /* a segment whose vaddr is far outside the code window: it has to be refused too */
    check_num("wrap vaddr", pm_spawn(pm, "bad-wrap", 0, 0), ENOEXEC);
    /* and a good image must still load: procmgr is alive and the loader still works */
    check("good loads", pm_spawn(pm, "math", 0, 0) >= 0);

    if (fails) say("[elf] FAILED\n"); else say("[elf] all passed\n");
    sys_exit();
}
