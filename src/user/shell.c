/* shell - a small native shell for the serial console. Lines are handed to Toybox as applets
 * ("ls /" runs "toybox ls /"); a few builtins and two escapes cover the rest. It has no
 * privileges: it starts programs by asking procmgr, like everyone else. */
#include "ulib.h"

static u64 console;
static long pm;
static char *linepage;

static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int starts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }

static void out(const char *s) {                    /* any length: pages go to the console zero-copy */
    u64 n = slen(s);
    while (n) {
        u64 chunk = n > 4096 ? 4096 : n;
        long r = sys_mmap(0, 1, PROT_WRITE);
        if (r == -1) return;
        mem_copy((char *)r, s, chunk);
        sys_send_pages(console, MSG_PRINT_PAGE, chunk, 0, (u64)r, 1, 0);
        sys_munmap((u64)r, 1);
        s += chunk; n -= chunk;
    }
}

static int has_shell_syntax(const char *s) {
    for (; *s; s++)
        if (*s == '|' || *s == ';' || *s == '&' || *s == '<' || *s == '>' || *s == '$' || *s == '(' ||
            *s == ')' || *s == '`' || *s == '*' || *s == '?' || *s == '\'' || *s == '"') return 1;
    return 0;
}

/* a quote character the command line parser can wrap the whole line in, or 0 if there is none */
static char quote_for(const char *s) {
    int sq = 0, dq = 0;
    for (; *s; s++) { if (*s == '\'') sq = 1; if (*s == '"') dq = 1; }
    return !sq ? '\'' : !dq ? '"' : 0;
}

static int read_line(char *buf, int max) {          /* -1 at end of input */
    struct msg m;
    sys_send(console, CON_LINEWAIT, 0, 0);
    sys_recv_from(&m, console);
    if ((long)m.a < 0) return -1;
    sys_send_pages(console, CON_LINEGET, 0, 0, (u64)linepage, 1, 1);
    sys_recv_from(&m, console);
    long len = (long)m.a;
    if (len < 0) return -1;
    int n = 0;
    while (n < len && n < max - 1 && linepage[n] != '\n') { buf[n] = linepage[n]; n++; }
    buf[n] = 0;
    return n;
}

static void wait_dead(long id) {
    struct msg m;
    for (;;) { sys_recv(&m); if (m.from == KERNEL_FROM && m.tag == MSG_TASK_DIED && m.a == (u64)id) return; }
}

static void run_linux(const char *cmd) {
    long id = pm_spawn_linux(pm, cmd);
    if (id == -2) out("mk: not found (is Toybox built in? see tools/build-toybox.sh)\n");
    else if (id < 0) out("mk: could not start the program\n");
    else wait_dead(id);
}

void _start(void) {
    console = (u64)ns_lookup("console");
    pm = ns_lookup("procmgr");
    sys_watch();
    linepage = (char *)sys_mmap(0, 1, PROT_WRITE);

    out("\nmicrokernel shell. Type 'help'.\n");
    for (;;) {
        char line[256], cmd[280];
        out("mk> ");
        int n = read_line(line, sizeof line);
        if (n < 0) { out("\n"); continue; }
        char *s = line;
        while (*s == ' ') s++;
        if (!*s) continue;

        if (streq(s, "help")) {
            out("  <command> [args]     run a Toybox command, e.g.  ls /   cat /etc/motd   wc\n"
                "  ls / | wc -l         lines with pipes, redirects, ; && $x ... run in Toybox's shell\n"
                "  sh                   start that shell interactively (exit or Ctrl-D to leave)\n"
                "  linux <prog> [args]  run a program from /linux, e.g.  linux hello-musl\n"
                "  native <prog>        run a program from /bin, e.g.  native fsdemo\n"
                "  help                 this text\n"
                "  halt                 power off\n"
                "Input: Backspace edits, Ctrl-C drops the line, Ctrl-D ends input (for wc, cat).\n");
        } else if (streq(s, "exit") || streq(s, "quit")) {
            out("mk: this is the top-level shell; use 'halt' to power off\n");
        } else if (streq(s, "halt") || streq(s, "poweroff")) {
            out("halting\n");
            sys_send(console, CON_HALT, 0, 0);
        } else if (starts(s, "linux ")) {
            run_linux(s + 6);
        } else if (starts(s, "native ")) {
            long id = pm_spawn(pm, s + 7, 0, 0);
            if (id < 0) out("mk: no such program in /bin\n"); else wait_dead(id);
        } else if (has_shell_syntax(s)) {                       /* pipes, redirects, ; && $x ...: hand it to toysh */
            char q = quote_for(s);
            if (!q) { out("mk: that line mixes quote types; type 'sh' and enter it there\n"); continue; }
            u64 i = 0;
            const char *pre = "toybox sh -c ";
            while (pre[i]) { cmd[i] = pre[i]; i++; }
            cmd[i++] = q;
            for (u64 j = 0; s[j] && i < sizeof cmd - 2; j++) cmd[i++] = s[j];
            cmd[i++] = q;
            cmd[i] = 0;
            run_linux(cmd);
        } else {
            u64 i = 0;
            const char *pre = "toybox ";
            while (pre[i]) { cmd[i] = pre[i]; i++; }
            for (u64 j = 0; s[j] && i < sizeof cmd - 1; j++) cmd[i++] = s[j];
            cmd[i] = 0;
            run_linux(cmd);
        }
    }
}
