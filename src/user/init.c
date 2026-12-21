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

/* Compare two packed names (16 bytes in two u64s). */
static int same(const u64 a[2], const u64 b[2]) {
    return a[0] == b[0] && a[1] == b[1];
}

/* Look up a bound name by its packed form; returns task id or -1. */
static long lookup_name(const char *name);

/* Look up a bound name by its packed form; returns task id or -1. */
static long lookup_name(const char *name) {
    u64 key[2];
    pack_name(name, key);
    for (int i = 0; i < MAX_NAMES; i++)
        if (names[i].used && same(names[i].w, key)) return names[i].id;
    return -1;
}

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

    /* Spawn blkdev with the VirtIO block device BAR address.
     * blk_bar is non-zero for legacy/transitional devices (I/O port or MMIO base);
     * it is 0 for pure modern devices that lack a common config capability.
     * sys_virtio_blk_legacy() is true whenever the device uses the legacy path,
     * so we spawn blkdev whenever either condition holds. */
    u64 blk_bar = sys_virtio_blk_bar();
    int has_blk = 0;                                              /* tells launch whether a block device exists */
    if (blk_bar || sys_virtio_blk_legacy()) {
        /* blkdev needs SPAWN_IO for sys_map_phys and SPAWN_BLK for block access */
        /* arg1 = 1 for legacy, 0 for modern */
        u64 is_legacy = sys_virtio_blk_legacy();
        bind_core("blkdev", sys_spawn("blkdev", SPAWN_IO | SPAWN_BLK | SPAWN_WATCH, blk_bar, is_legacy));

        /* Spawn ext4fs after blkdev is registered */
        bind_core("ext4fs", sys_spawn("ext4fs", SPAWN_WATCH, 0, 0));
        has_blk = 1;
    }

    if (flags & 1) sys_spawn("shell", 0, 0, 0);                   /* interactive: a prompt on the serial port */
    else           sys_spawn("launch", 0, (u64)has_blk, 0);       /* otherwise: the scripted demo session */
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
