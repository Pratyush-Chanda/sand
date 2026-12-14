/* ns-test - regression test for S4 (name spoofing).
 *
 * A name claim is a capability, not ambient authority:
 *   - the kernel only lets a task register its own program name,
 *   - init binds the core service names to the servers it starts,
 *   - a name that is taken is never handed to another task,
 *   - a name is released when its owner dies, so a restarted server can take it back.
 *
 * The test checks each of those, plus that the real servers still work afterwards. It prints
 * one "[ns] ok" or "[ns] FAIL" line per check and ends with "[ns] all passed" or "[ns] FAILED".
 */
#include "ulib.h"

static long console;
static int fails;

static void say(const char *s) { print16(console, s); }

static void check(const char *what, int ok) {
    if (ok) say("[ns] ok   ");
    else { say("[ns] FAIL "); fails++; }
    say(what);
    say("\n");
}

/* try to steal `name`: the claim must be refused and the name must still point at `owner` */
static void try_spoof(const char *name, long owner, const char *refused, const char *intact) {
    long r = ns_register(name);
    check(refused, r < 0);
    check(intact, ns_lookup(name) == owner);
}

/* wait for a task to die (we watch the kernel for death notices) */
static void wait_dead(long id) {
    struct msg m;
    for (;;) {
        sys_recv(&m);
        if (m.from == KERNEL_FROM && m.tag == MSG_TASK_DIED && m.a == (u64)id) return;
    }
}

/* ask a ns-srv instance to exit and wait until it is gone */
static void stop_srv(long id) {
    sys_send((u64)id, 0, 0, 0);
    wait_dead(id);
}

void _start(void) {
    console = ns_lookup("console");
    if (console < 0) { sys_exit(); }
    sys_watch();                                   /* we wait for services we start to die */
    long pm = ns_lookup("procmgr");
    long vfs = ns_lookup("vfs");
    long lx  = ns_lookup("linux");

    /* 1. the core service names: nobody may claim them */
    try_spoof("console", console, "reject console", "owner console");
    try_spoof("vfs",     vfs,     "reject vfs",     "owner vfs");
    try_spoof("procmgr", pm,      "reject procmgr", "owner procmgr");
    try_spoof("linux",   lx,      "reject linux",   "owner linux");

    /* 2. a name that is free but belongs to another program. init would have accepted it,
     *    so this checks the kernel rule on its own. (Do not look the name up afterwards:
     *    looking up a name that does not exist waits for it.) */
    check("reject shell", ns_register("shell") < 0);

    /* 3. names that are not names */
    check("reject empty", ns_register("") < 0);
    check("reject 16char", ns_register("aaaaaaaaaaaaaaaa") < 0);

    /* 4. a task may still claim the name it owns, and only once */
    check("own name", ns_register("ns-test") >= 0);
    long own = ns_lookup("ns-test");
    check("own again", ns_register("ns-test") >= 0);
    check("own kept", ns_lookup("ns-test") == own);

    /* 5. a second instance of a program cannot take the name over. The kernel lets it claim
     *    (it is its own program name), so this is init's no-overwrite rule at work: the
     *    second instance reports what init answered. */
    long s1 = pm_spawn(pm, "ns-srv", 0, 0);
    if (s1 < 0) {
        say("[ns] no ns-srv\n");
    } else {
        check("srv up", call((u64)s1, MSG_ADD, 1, 2) == 3);
        check("srv bound", ns_lookup("ns-srv") == s1);
        check("srv allowed", call((u64)s1, MSG_MUL, 0, 0) == 0);   /* init accepted the claim */
        long s2 = pm_spawn(pm, "ns-srv", 0, 0);
        if (s2 < 0) {
            say("[ns] no 2nd ns-srv\n");
        } else {
            check("srv2 up", call((u64)s2, MSG_ADD, 1, 2) == 3);
            check("srv2 refused", call((u64)s2, MSG_MUL, 0, 0) == (u64)-1);  /* init said no */
            check("srv name kept", ns_lookup("ns-srv") == s1);
            stop_srv(s2);
        }
        /* 6. a service that dies frees its name: a new instance may take it back */
        stop_srv(s1);
        long s3 = pm_spawn(pm, "ns-srv", 0, 0);
        if (s3 < 0) {
            say("[ns] no 3rd ns-srv\n");
        } else {
            check("srv3 up", call((u64)s3, MSG_ADD, 1, 2) == 3);
            check("srv3 rebound", call((u64)s3, MSG_MUL, 0, 0) == 0);
            check("srv3 bound", ns_lookup("ns-srv") == s3);
            stop_srv(s3);
        }
    }

    /* 7. a program with the same name as a core service cannot take it over */
    long v2 = pm_spawn(pm, "vfs", 0, 0);
    if (v2 >= 0) check("vfs not taken", ns_lookup("vfs") == vfs);
    else say("[ns] no 2nd vfs\n");

    /* 8. and the real servers still do their job */
    long mth = pm_spawn(pm, "math", 0, 0);
    if (mth >= 0) {
        long math = ns_lookup("math");            /* the first instance, or the one just started */
        try_spoof("math", math, "reject math", "owner math");
        check("math works", call((u64)math, MSG_ADD, 20, 22) == 42);
    } else {
        say("[ns] no math\n");
    }

    if (fails) say("[ns] FAILED\n");
    else say("[ns] all passed\n");
    sys_exit();
}
