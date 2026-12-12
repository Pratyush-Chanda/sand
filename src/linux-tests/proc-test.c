/* Process tests for the Linux layer: fork, wait4, pipes, execve, kill, error cases. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); if (!ok_) fails++; printf("[proc] %-34s %s\n", name, ok_ ? "ok" : "FAILED"); } while (0)

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);          /* no buffered output to duplicate across fork */
    int st;

    /* 1. fork, exit status, waitpid */
    pid_t c = fork();
    if (c == 0) _exit(7);
    pid_t w = waitpid(c, &st, 0);
    CHECK("fork + waitpid exit status", w == c && WIFEXITED(st) && WEXITSTATUS(st) == 7);

    /* 2. the child gets a copy of memory, not shared memory */
    int x = 1;
    c = fork();
    if (c == 0) { x = 2; _exit(x == 2 ? 0 : 1); }
    waitpid(c, &st, 0);
    CHECK("child writes do not reach parent", x == 1 && WEXITSTATUS(st) == 0);

    /* 3. pipe between parent and child; EOF when the writer exits */
    int p[2];
    CHECK("pipe()", pipe(p) == 0);
    c = fork();
    if (c == 0) { close(p[0]); write(p[1], "ping through a pipe", 19); _exit(0); }
    close(p[1]);
    char buf[64];
    ssize_t n = read(p[0], buf, sizeof buf);
    CHECK("pipe read data", n == 19 && memcmp(buf, "ping through a pipe", 19) == 0);
    CHECK("pipe read EOF after writer exits", read(p[0], buf, sizeof buf) == 0);
    close(p[0]);
    waitpid(c, &st, 0);

    /* 4. a writer that blocks on a full pipe: 20000 bytes through a 4096-byte pipe */
    pipe(p);
    c = fork();
    if (c == 0) {
        close(p[0]);
        char chunk[1000];
        for (int i = 0; i < 20; i++) { memset(chunk, 'a' + i, sizeof chunk); if (write(p[1], chunk, sizeof chunk) != (ssize_t)sizeof chunk) _exit(1); }
        _exit(0);
    }
    close(p[1]);
    long total = 0, sum = 0;
    while ((n = read(p[0], buf, sizeof buf)) > 0) { total += n; for (ssize_t i = 0; i < n; i++) sum += (unsigned char)buf[i]; }
    long expect = 0;
    for (int i = 0; i < 20; i++) expect += 1000L * ('a' + i);
    CHECK("20000 bytes through a small pipe", total == 20000 && sum == expect);
    close(p[0]);
    waitpid(c, &st, 0);

    /* 5. writing to a pipe nobody reads: EPIPE (SIGPIPE is not delivered yet) */
    pipe(p);
    close(p[0]);
    signal(SIGPIPE, SIG_IGN);
    errno = 0;
    CHECK("write without reader -> EPIPE", write(p[1], "x", 1) == -1 && errno == EPIPE);
    close(p[1]);

    /* 6. execve, with stdout redirected into a pipe (dup2 + exec keeps the descriptor) */
    pipe(p);
    c = fork();
    if (c == 0) {
        dup2(p[1], 1);
        close(p[0]); close(p[1]);
        execl("/linux/hello-musl", "hello-musl", (char *)0);
        _exit(99);
    }
    close(p[1]);
    char out[256];
    long got = 0;
    while ((n = read(p[0], out + got, sizeof out - 1 - got)) > 0) got += n;
    out[got] = 0;
    waitpid(c, &st, 0);
    CHECK("execve ran another program", WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK("its output arrived through the pipe", strstr(out, "[musl] hello: argc=1") != NULL && strstr(out, "malloc ok") != NULL);
    close(p[0]);

    /* 7. execve of a missing file fails in the child */
    c = fork();
    if (c == 0) { execl("/linux/does-not-exist", "x", (char *)0); _exit(errno == ENOENT ? 42 : 43); }
    waitpid(c, &st, 0);
    CHECK("execve of a missing file -> ENOENT", WEXITSTATUS(st) == 42);

    /* 8. execve of something that is not an ELF program */
    c = fork();
    if (c == 0) { execl("/etc/motd", "motd", (char *)0); _exit(errno == EACCES ? 44 : 45); }
    waitpid(c, &st, 0);
    CHECK("execve of a non-executable file", WEXITSTATUS(st) == 44);

    /* 9. kill a child that is blocked reading a pipe */
    pipe(p);
    c = fork();
    if (c == 0) { char b; read(p[0], &b, 1); _exit(0); }
    CHECK("kill(SIGKILL)", kill(c, SIGKILL) == 0);
    waitpid(c, &st, 0);
    CHECK("child reported as killed by signal 9", WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
    close(p[0]); close(p[1]);

    /* 10. wait with no children; kill of a process that does not exist */
    errno = 0;
    CHECK("wait without children -> ECHILD", wait(&st) == -1 && errno == ECHILD);
    errno = 0;
    CHECK("kill of a missing pid -> ESRCH", kill(999, 0) == -1 && errno == ESRCH);

    /* 11. many short-lived children reuse task slots */
    int good = 0;
    for (int i = 0; i < 40; i++) {
        c = fork();
        if (c == 0) _exit(i & 63);
        if (c > 0 && waitpid(c, &st, 0) == c && WEXITSTATUS(st) == (i & 63)) good++;
    }
    CHECK("40 fork/wait cycles", good == 40);

    /* 12. clocks and sleeping */
    struct timespec t0, t1, rt;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    struct timespec nap = { 0, 250000000 };
    nanosleep(&nap, NULL);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK("nanosleep(250 ms) took 250..400 ms", ms >= 250 && ms <= 400);
    clock_gettime(CLOCK_REALTIME, &rt);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    CHECK("realtime clock is after 2025", rt.tv_sec > 1735689600);
    CHECK("gettimeofday and time() agree", labs((long)tv.tv_sec - (long)time(NULL)) <= 1 && labs((long)tv.tv_sec - (long)rt.tv_sec) <= 1);

    /* 13. preemption: a child that spins forever must not stop the parent from sleeping, waking up and killing it */
    c = fork();
    if (c == 0) { volatile unsigned long i = 0; for (;;) i++; }
    clock_gettime(CLOCK_MONOTONIC, &t0);
    nap.tv_nsec = 300000000;
    nanosleep(&nap, NULL);                                      /* only possible if the spinner is preempted */
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK("parent sleeps on while a child spins", ms >= 300 && ms <= 600);
    kill(c, SIGKILL);
    waitpid(c, &st, 0);
    CHECK("the spinner can be killed", WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);

    /* 14. two sleepers share the time: sleeping children finish together, not one after the other */
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < 3; i++) { c = fork(); if (c == 0) { struct timespec s = { 0, 400000000 }; nanosleep(&s, NULL); _exit(0); } }
    for (int i = 0; i < 3; i++) wait(&st);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK("3 children sleeping 400 ms: ~400 ms total", ms >= 400 && ms <= 900);

    printf("[proc] %s\n", fails ? "SOME TESTS FAILED" : "all passed");
    return fails != 0;
}
