/* launch-ns - quick test for ns-test only */
#include "ulib.h"

static long pm;

static void wait_dead(long id) {
    struct msg m;
    for (;;) { sys_recv(&m); if (m.from == KERNEL_FROM && m.tag == MSG_TASK_DIED && m.a == (u64)id) return; }
}

void _start(void) {
    long console = ns_lookup("console");
    pm = ns_lookup("procmgr");
    sys_watch();
    print16(console, "[launch-ns] up\n");

    long t = pm_spawn(pm, "ns-test", 0, 0);
    if (t >= 0) wait_dead(t);
    else print16(console, "[test] no ns-test\n");

    sys_exit();
}