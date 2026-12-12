/* math - a tiny request/reply server. */
#include "ulib.h"

void _start(void) {
    ns_register("math");
    for (;;) {
        struct msg m;
        sys_recv(&m);
        u64 r = 0;
        if (m.tag == MSG_ADD) r = m.a + m.b;
        else if (m.tag == MSG_MUL) r = m.a * m.b;
        sys_send(m.from, MSG_REPLY, r, 0);
    }
}
