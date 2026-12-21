/* syscall-nr-test.c - regression test for the Linux syscall dispatch numbers.
 *
 * Two kinds of checks:
 *  * Dispatch: numbers that were removed from the table (54, 118, 119, 127)
 *    must return -ENOSYS ("this number is not wired at all").
 *  * Functional: the mutation syscalls that linuxsrv routes to ramfs
 *    (rename 82, unlink 87, mkdirat 258, renameat 264, unlinkat 263) must
 *    actually perform the operation, not merely avoid -ENOSYS.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); if (!ok_) fails++; \
    printf("[nr] %-34s %s\n", name, ok_ ? "ok" : "FAILED"); } while (0)

/* create an empty file; returns 0 on success */
static long touch(const char *path) {
    int fd = open(path, O_CREAT | O_WRONLY, 0644);
    if (fd < 0) return -1;
    close(fd);
    return 0;
}

int main(void) {
    long r;

    /* ramfs only creates "/" at init; /tmp must exist for the tests below */
    (void)mkdir("/tmp", 0755);

    /* ---- functional checks ------------------------------------------ */

    /* rename(82): /tmp/nr-a -> /tmp/nr-b */
    if (touch("/tmp/nr-a") == 0) {
        r = syscall(82, "/tmp/nr-a", "/tmp/nr-b");
        CHECK("rename(82) /tmp/nr-a -> /tmp/nr-b", r == 0);
        CHECK("rename target exists", open("/tmp/nr-b", O_RDONLY) >= 0);
        CHECK("rename source gone", open("/tmp/nr-a", O_RDONLY) == -1 && errno == ENOENT);
        (void)unlink("/tmp/nr-b");
    } else {
        CHECK("setup: create /tmp/nr-a", 0);
    }

    /* unlink(87): create then unlink /tmp/nr-c */
    if (touch("/tmp/nr-c") == 0) {
        r = syscall(87, "/tmp/nr-c");
        CHECK("unlink(87) /tmp/nr-c", r == 0);
        CHECK("unlinked path gone", open("/tmp/nr-c", O_RDONLY) == -1 && errno == ENOENT);
    } else {
        CHECK("setup: create /tmp/nr-c", 0);
    }

    /* mkdirat(258): create /tmp/nr-dir */
    r = syscall(258, AT_FDCWD, "/tmp/nr-dir", 0755);
    CHECK("mkdirat(258) /tmp/nr-dir", r == 0);
    if (r == 0) {
        /* remove it via unlinkat(263) with AT_REMOVEDIR (0x200) */
        r = syscall(263, AT_FDCWD, "/tmp/nr-dir", 0x200);
        CHECK("unlinkat(263) AT_REMOVEDIR /tmp/nr-dir", r == 0);
        CHECK("removed dir gone", open("/tmp/nr-dir", O_RDONLY) == -1 && errno == ENOENT);
    }

    /* renameat(264): /tmp/nr-d -> /tmp/nr-e */
    if (touch("/tmp/nr-d") == 0) {
        r = syscall(264, AT_FDCWD, "/tmp/nr-d", AT_FDCWD, "/tmp/nr-e");
        CHECK("renameat(264) /tmp/nr-d -> /tmp/nr-e", r == 0);
        CHECK("renameat target exists", open("/tmp/nr-e", O_RDONLY) >= 0);
        CHECK("renameat source gone", open("/tmp/nr-d", O_RDONLY) == -1 && errno == ENOENT);
        (void)unlink("/tmp/nr-e");
    } else {
        CHECK("setup: create /tmp/nr-d", 0);
    }

    /* unlinkat(263): create then unlinkat /tmp/nr-f */
    if (touch("/tmp/nr-f") == 0) {
        r = syscall(263, AT_FDCWD, "/tmp/nr-f", 0);
        CHECK("unlinkat(263) /tmp/nr-f", r == 0);
        CHECK("unlinkat path gone", open("/tmp/nr-f", O_RDONLY) == -1 && errno == ENOENT);
    } else {
        CHECK("setup: create /tmp/nr-f", 0);
    }

    /* ---- dispatch checks: removed numbers must be ENOSYS ------------ */
    r = syscall(54, 0, 0, 0);
    CHECK("nr 54 -> ENOSYS (ioctl moved to 16)", r == -1 && errno == ENOSYS);
    r = syscall(127, 0, 0, 0);
    CHECK("nr 127 -> ENOSYS (rt_sigreturn moved to 15)", r == -1 && errno == ENOSYS);
    r = syscall(118, 0, 0, 0);
    CHECK("nr 118 -> ENOSYS", r == -1 && errno == ENOSYS);
    r = syscall(119, 0, 0, 0);
    CHECK("nr 119 -> ENOSYS", r == -1 && errno == ENOSYS);

    if (fails) {
        printf("[nr] %d FAILURES\n", fails);
        return 1;
    }
    printf("[nr] all passed\n");
    return 0;
}
