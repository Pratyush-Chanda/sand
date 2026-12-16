/* launch - the first "session". Finds the servers by name and starts programs via procmgr. */
#include "ulib.h"

static long pm;

static void wait_dead(long id) {                      /* block until that task is gone */
    struct msg m;
    for (;;) { sys_recv(&m); if (m.from == KERNEL_FROM && m.tag == MSG_TASK_DIED && m.a == (u64)id) return; }
}
static void run_linux(const char *cmd) {              /* start a Linux program and wait for it */
    long id = pm_spawn_linux(pm, cmd);
    if (id >= 0) wait_dead(id);
}

void _start(void) {
    long console = ns_lookup("console");
    pm = ns_lookup("procmgr");
    sys_watch();
    print16(console, "[launch] up\n");

    pm_spawn(pm, "math", 0, 0);
    pm_spawn(pm, "client-a", 0, 0);
    pm_spawn(pm, "client-b", 0, 0);
    pm_spawn(pm, "fsdemo", 0, 0);
    if (pm_spawn(pm, "nope", 0, 0) < 0)                           /* error path demo */
        print16(console, "[pm] nope: -1\n");

    run_linux("hello-raw");                                       /* a Linux program, no libc */
    run_linux("hello-musl");                                      /* a real musl-libc program */
    run_linux("proc-test");                                       /* fork, wait, pipes, execve, kill */
    run_linux("toybox echo hello from toybox");
    run_linux("toybox uname -a");
    run_linux("toybox pwd");
    run_linux("toybox ls /");
    run_linux("toybox ls -l /etc");
    run_linux("toybox cat /etc/motd");
    run_linux("toybox wc /hello.txt /etc/motd");
    run_linux("toybox head -n 1 /etc/motd");
    run_linux("toybox stat /hello.txt");
    run_linux("toybox sh -c 'ls / | wc -l'");                  /* a pipeline run by Toybox's shell */
    run_linux("toybox cat /nope");
    run_linux("toybox mkdir /newdir");
    long t = pm_spawn(pm, "ns-test", 0, 0);              /* S4 regression test */
    if (t >= 0) wait_dead(t);
    else print16(console, "[test] no ns-test\n");
    long e = pm_spawn(pm, "elf-test", 0, 0);            /* S13 regression test */
    if (e >= 0) wait_dead(e);
    else print16(console, "[test] no elf-test\n");
    long f = pm_spawn(pm, "esc-test", 0, 0);            /* S14 regression test */
    if (f >= 0) wait_dead(f);
    else print16(console, "[test] no esc-test\n");
    long s = pm_spawn(pm, "fs-test", 0, 0);             /* Phase 1: ramfs regression test */
    if (s >= 0) wait_dead(s);
    else print16(console, "[test] no fs-test\n");
    sys_exit();
}
