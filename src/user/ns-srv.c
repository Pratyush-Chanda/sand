/* ns-srv - a helper for the S4 regression test. It registers its own program name, answers
 * MSG_ADD with the sum and MSG_MUL with what the name service answered when it registered
 * (0 = accepted, -1 = refused), and exits when it gets any other tag, so the test can watch
 * it die and then start it again. */
#include "ulib.h"

void _start(void) {
    long reg = ns_register("ns-srv");
    for (;;) {
        struct msg m;
        sys_recv(&m);
        if (m.tag == MSG_ADD) { sys_send(m.from, MSG_REPLY, m.a + m.b, 0); continue; }
        if (m.tag == MSG_MUL) { sys_send(m.from, MSG_REPLY, (u64)reg, 0); continue; }
        sys_exit();
    }
}
