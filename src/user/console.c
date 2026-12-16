/* console - userspace serial driver. Runs with IOPL=3 so it may use port I/O.
 * Output: short text inline (MSG_PRINT) or a whole shared page (MSG_PRINT_PAGE).
 * Input: the serial port interrupts arrive as messages; this server echoes keystrokes, edits
 * lines (backspace, Ctrl-C, Ctrl-D) and queues finished lines for whoever asks. */
#include "ulib.h"

#define WINDOW 0x60000000ULL         /* where granted pages get mapped into this task */
#define COM1   0x3F8
#define QLINES 4
#define LINEMAX 256

static void putc(u8 c) {
    while (!(inb(COM1 + 5) & 0x20)) {}
    outb(COM1, c);
}
/* ---- output filter ---------------------------------------------------------
 * Bytes that come from user space must not be able to drive the operator's terminal:
 * an escape sequence could hide or forge output, or rewrite what is on the screen.
 * Text from a program is therefore printed with every control character replaced by '?',
 * one output byte per input byte, so the cursor does not drift. Well-formed UTF-8 is
 * kept as it is, except for the two-byte form of the C1 controls (U+0080..U+009F),
 * which terminals act on as well. */
#define FILT_HOLD 4
static u8 filt_buf[FILT_HOLD];            /* a UTF-8 sequence held until it is complete */
static int filt_len, filt_need;

static void filt_emit(int ok) {           /* print the held sequence, or '?' for each of its bytes */
    for (int i = 0; i < filt_len; i++) putc(ok ? filt_buf[i] : (u8)'?');
    filt_len = 0;
}
static void filt_flush(void) { if (filt_len) filt_emit(0); }

static void filt_byte(u8 b) {
    if (filt_len) {                       /* completing a held sequence */
        if (b >= 0x80 && b <= 0xBF) {
            filt_buf[filt_len++] = b;
            if (filt_len < filt_need) return;
            /* only the two-byte form (C2 80..C2 9F) can hold a C1 control */
            filt_emit(!(filt_buf[0] == 0xC2 && filt_buf[1] <= 0x9F));
            return;
        }
        filt_emit(0);                     /* the sequence was broken: it was not text */
    }
    if (b >= 0xC2 && b <= 0xF4) {         /* a lead byte: hold it until the sequence is complete */
        filt_buf[0] = b; filt_len = 1;
        filt_need = (b < 0xE0) ? 2 : (b < 0xF0) ? 3 : 4;
        return;
    }
    if (b < 0x20 && b != '\t' && b != '\n' && b != '\r') { putc('?'); return; }  /* C0 control */
    if (b == 0x7F) { putc('?'); return; }                                /* DEL */
    if (b >= 0x80 && b <= 0x9F) { putc('?'); return; }                   /* stray C1 or continuation */
    putc(b);                                                           /* printable ASCII or 0xA0.. */
}
static void filt_bytes(const u8 *p, u64 n) { for (u64 i = 0; i < n; i++) filt_byte(p[i]); }

/* the console's own text is not filtered, but a half-held sequence has to be let go
 * first so that the console's words do not end up behind it */
static void puts_(const char *s) { filt_flush(); while (*s) putc((u8)*s++); }

/* ---- line discipline ---------------------------------------------------------------------- */
static char lines[QLINES][LINEMAX];          /* finished lines, each ending in '\n' */
static int  lens[QLINES];                    /* length, or -1 for "end of input" (Ctrl-D) */
static int  qhead, qcount;
static char cur[LINEMAX];                    /* the line being typed */
static int  curlen;
static int  esc;                             /* inside an escape sequence (arrow keys etc.): ignore it */
static long waiter = -1;                     /* a task blocked in CON_LINEWAIT */
static u64 linux_server = 0;                 /* linux personality server for signal delivery */

/* length of the next line, or -1 for end of input; end of input is delivered only once */
static long line_status(void) {
    long l = lens[qhead];
    if (l < 0) { qhead = (qhead + 1) % QLINES; qcount--; }
    return l;
}

static void queue_line(int len) {
    if (qcount == QLINES) return;            /* type-ahead is full: drop */
    int slot = (qhead + qcount) % QLINES;
    if (len >= 0) mem_copy(lines[slot], cur, (u64)len);
    lens[slot] = len;
    qcount++;
    if (waiter >= 0) {                       /* someone was waiting: tell them a line is ready */
        long w = waiter;
        waiter = -1;
        sys_send((u64)w, MSG_REPLY, (u64)line_status(), 0);
    }
}

static void key(u8 c) {
    if (esc == 1) { esc = (c == '[' || c == 'O') ? 2 : 0; return; }
    if (esc == 2) { if (c >= 0x40 && c <= 0x7E) esc = 0; return; }
    if (c == 0x1B) { esc = 1; return; }
    if (c == '\r' || c == '\n') {
        puts_("\r\n");
        if (curlen < LINEMAX - 1) cur[curlen++] = '\n';
        queue_line(curlen);
        curlen = 0;
    } else if (c == 0x7F || c == 0x08) {                    /* backspace */
        if (curlen) { curlen--; puts_("\b \b"); }
    } else if (c == 3) {                                    /* Ctrl-C: send SIGINT to foreground process group */
        puts_("^C\r\n");
        curlen = 0;
        if (linux_server) {
            sys_send(linux_server, CON_SIGINT, 0, 0);
        }
    } else if (c == 4) {                                    /* Ctrl-D on an empty line: end of input */
        if (!curlen) queue_line(-1);
    } else if (c >= 0x20 && c < 0x7F) {
        if (curlen < LINEMAX - 2) { cur[curlen++] = (char)c; filt_flush(); putc(c); }
    }
}

static void drain(void) { while (inb(COM1 + 5) & 1) key(inb(COM1)); }

void _start(void) {
    ns_register("console");
    outb(COM1 + 1, 0x01);                    /* interrupt when a byte arrives */
    sys_irq_register(4);
    linux_server = ns_lookup("linux");
    drain();
    for (;;) {
        struct msg m;
        sys_recv_win(&m, WINDOW, 1);
        if (m.from == KERNEL_FROM) {
            if (m.tag == MSG_IRQ) { drain(); sys_irq_ack(4); }
            continue;
        }
        switch (m.tag) {
        case MSG_PRINT: {
            union { u64 w[2]; char c[16]; } u = { { m.a, m.b } };
            int n = 0;
            while (n < 16 && u.c[n]) n++;                    /* the text ends at the first NUL */
            filt_bytes((const u8 *)u.c, (u64)n);
            break;
        }
        case MSG_PRINT_PAGE:
            if (m.map_n) {
                const char *p = (const char *)m.map_va;      /* zero-copy: the sender's own page */
                u64 len = m.a > 4096 ? 4096 : m.a;
                filt_bytes((const u8 *)p, len);
                sys_munmap(m.map_va, m.map_n);
            }
            break;
        case CON_LINEWAIT:
            if (qcount) sys_send(m.from, MSG_REPLY, (u64)line_status(), 0);
            else waiter = (long)m.from;                      /* answered when a line is finished */
            break;
        case CON_LINEGET: {
            long len = -1;
            if (m.map_n && qcount && lens[qhead] >= 0) {
                len = lens[qhead];
                mem_copy((void *)m.map_va, lines[qhead], (u64)len);
            }
            if (qcount) { qhead = (qhead + 1) % QLINES; qcount--; }
            if (m.map_n) sys_munmap(m.map_va, m.map_n);
            sys_send(m.from, MSG_REPLY, (u64)len, 0);
            break;
        }
        case CON_HALT:
            puts_("[console] powering off\r\n");
            outl(0xF4, 0);                                   /* QEMU isa-debug-exit */
            outw(0x604, 0x2000);                             /* QEMU q35 ACPI power off */
            outw(0xB004, 0x2000);                            /* older QEMU / Bochs */
            break;
        }
    }
}
