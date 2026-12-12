/* init - first task (always id 0). Starts the core servers, then acts as the name service:
 * servers register by name, clients look them up (and wait if the name isn't there yet). */
#include "ulib.h"

#define MAX_NAMES   16
#define MAX_WAITERS 16

struct entry  { u64 w[2]; long id; int used; };
struct waiter { u64 w[2]; long client; int used; };
static struct entry names[MAX_NAMES];
static struct waiter waiters[MAX_WAITERS];

static int same(const u64 *a, const u64 *b) { return a[0] == b[0] && a[1] == b[1]; }

void _start(u64 flags) {                                          /* flags bit 0: booted "interactive" */
    sys_spawn("console", SPAWN_IO, 0, 0);                        /* only init may grant these */
    sys_spawn("vfs", SPAWN_INITRD, 0, 0);
    sys_spawn("procmgr", SPAWN_PROCMGR, 0, 0);
    sys_spawn("linuxsrv", SPAWN_LINUX, 0, 0);                     /* the Linux personality */
    if (flags & 1) sys_spawn("shell", 0, 0, 0);                   /* interactive: a prompt on the serial port */
    else           sys_spawn("launch", 0, 0, 0);                  /* otherwise: the scripted demo session */
    /* never send to a client unprompted: a name service that blocks on one deadlocks */

    for (;;) {
        struct msg m;
        sys_recv(&m);
        u64 key[2] = { m.a, m.b };
        if (m.tag == NS_REGISTER) {
            int slot = -1;
            for (int i = 0; i < MAX_NAMES && slot < 0; i++)
                if (names[i].used && same(names[i].w, key)) slot = i;
            for (int i = 0; i < MAX_NAMES && slot < 0; i++)
                if (!names[i].used) slot = i;
            if (slot < 0) { sys_send(m.from, MSG_REPLY, (u64)-1, 0); continue; }
            names[slot].used = 1; names[slot].w[0] = key[0]; names[slot].w[1] = key[1];
            names[slot].id = (long)m.from;
            sys_send(m.from, MSG_REPLY, 0, 0);
            for (int i = 0; i < MAX_WAITERS; i++)                  /* wake anyone waiting for it */
                if (waiters[i].used && same(waiters[i].w, key)) {
                    waiters[i].used = 0;
                    sys_send((u64)waiters[i].client, MSG_REPLY, (u64)names[slot].id, 0);
                }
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
        }
    }
}
