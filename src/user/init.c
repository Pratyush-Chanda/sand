/* init - first task (always id 0). Starts the core servers, then acts as the name service:
 * init binds the core service names to the servers it starts, other programs register their
 * own program name, and clients look names up (and wait if the name isn't there yet). */
#include "ulib.h"

#define MAX_NAMES   16
#define MAX_WAITERS 16

struct entry  { u64 w[2]; long id; int used; };
struct waiter { u64 w[2]; long client; int used; };
static struct entry names[MAX_NAMES];
static struct waiter waiters[MAX_WAITERS];

static int same(const u64 *a, const u64 *b) { return a[0] == b[0] && a[1] == b[1]; }

/* Bind a name to a task. A name that is already taken is never given to another task; the
 * task that owns it may register again (that is a no-op). 0 on success, -1 if refused. */
static int bind(const u64 key[2], long id) {
    int slot = -1;
    for (int i = 0; i < MAX_NAMES && slot < 0; i++)
        if (names[i].used && same(names[i].w, key)) slot = i;
    if (slot >= 0) return names[slot].id == id ? 0 : -1;
    for (int i = 0; i < MAX_NAMES && slot < 0; i++)
        if (!names[i].used) slot = i;
    if (slot < 0) return -1;
    names[slot].used = 1; names[slot].w[0] = key[0]; names[slot].w[1] = key[1];
    names[slot].id = id;
    for (int i = 0; i < MAX_WAITERS; i++)                        /* wake anyone waiting for it */
        if (waiters[i].used && same(waiters[i].w, key)) {
            waiters[i].used = 0;
            sys_send((u64)waiters[i].client, MSG_REPLY, (u64)id, 0);
        }
    return 0;
}

/* bind a core service name to the task init started for it */
static void bind_core(const char *name, long id) {
    u64 key[2];
    if (id < 0) return;                                          /* the spawn failed: no service */
    pack_name(name, key);
    bind(key, id);
}

void _start(u64 flags) {                                          /* flags bit 0: booted "interactive" */
    /* Watch for deaths: when a service dies its name must be released, so a restarted server
     * can take it back. The kernel only recycles a task slot once every watcher has seen the
     * death, so a released name can never end up pointing at an unrelated task that reused it. */
    /* init needs WATCH to track service deaths and release names */
    sys_watch();
    /* init owns the core service names: it binds them to the servers it starts, so no task
     * can claim them. Only init may grant these capabilities. */
    bind_core("console", sys_spawn("console", SPAWN_IO | SPAWN_WATCH, 0, 0));
    bind_core("vfs", sys_spawn("vfs", SPAWN_INITRD | SPAWN_WATCH, 0, 0));
    bind_core("ramfs", sys_spawn("ramfs", SPAWN_WATCH, 0, 0));               /* writable in-memory filesystem */
    bind_core("procmgr", sys_spawn("procmgr", SPAWN_PROCMGR | SPAWN_WATCH, 0, 0));
    bind_core("linux", sys_spawn("linuxsrv", SPAWN_LINUX | SPAWN_WATCH, 0, 0)); /* the Linux personality */
    if (flags & 1) sys_spawn("shell", 0, 0, 0);                   /* interactive: a prompt on the serial port */
    else           sys_spawn("launch", 0, 0, 0);                  /* otherwise: the scripted demo session */
    /* never send to a client unprompted: a name service that blocks on one deadlocks */

    for (;;) {
        struct msg m;
        sys_recv(&m);
        u64 key[2] = { m.a, m.b };
        if (m.tag == NS_REGISTER) {
            /* the kernel has already checked that the sender owns this program name */
            sys_send(m.from, MSG_REPLY, (u64)bind(key, (long)m.from), 0);
        } else if (m.tag == NS_LOOKUP) {
            int found = 0;
            for (int i = 0; i < MAX_NAMES && !found; i++)
                if (names[i].used && same(names[i].w, key)) {
                    sys_send(m.from, MSG_REPLY, (u64)names[i].id, 0);
                    found = 1;
                }
            if (found) continue;
            for (int i = 0; i < MAX_WAITERS; i++)
                if (!waiters[i].used) {
                    waiters[i].used = 1; waiters[i].w[0] = key[0]; waiters[i].w[1] = key[1];
                    waiters[i].client = (long)m.from;
                    break;
                }
        } else if (m.tag == MSG_TASK_DIED && m.from == KERNEL_FROM) {
            /* The owner died: release its name so a restarted server can take it back, and
             * drop the waiters that were waiting on a client that is gone. */
            long dead = (long)m.a;
            for (int i = 0; i < MAX_NAMES; i++)
                if (names[i].used && names[i].id == dead) names[i].used = 0;
            for (int i = 0; i < MAX_WAITERS; i++)
                if (waiters[i].used && waiters[i].client == dead) waiters[i].used = 0;
        }
    }
}
