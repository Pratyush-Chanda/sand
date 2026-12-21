/* syscall-nr-test.c - regression test for the Linux syscall dispatch numbers.
 *
 * Each check issues a syscall by number and asserts the number dispatches to
 * the intended handler (anything but -ENOSYS) or to the intended error
 * (-EROFS for ops the read-only initrd cannot perform). -ENOSYS means "this
 * number is not wired at all".
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); if (!ok_) fails++; \
    printf("[nr] %-34s %s\n", name, ok_ ? "ok" : "FAILED"); } while (0)

int main(void) {
    long r;

    /* ioctl lives at 16 and is implemented: an invalid fd is rejected, but not as ENOSYS */
    r = syscall(16, -1, 0, 0);
    CHECK("ioctl nr 16 dispatched (not ENOSYS)", !(r == -1 && errno == ENOSYS));

    /* rt_sigreturn is 15: it never returns, so it cannot be invoked here;
       the static check (src/tools/check-syscall-nrs.sh) covers its number. */

    /* rename(82) and unlink(87): handlers installed; missing paths -> ENOENT */
    r = syscall(82, "/tmp/nr-no-such-a", "/tmp/nr-no-such-b");
    CHECK("rename nr 82 dispatched (ENOENT, not ENOSYS)", !(r == -1 && errno == ENOSYS));
    r = syscall(87, "/tmp/nr-no-such-c");
    CHECK("unlink nr 87 dispatched (ENOENT, not ENOSYS)", !(r == -1 && errno == ENOSYS));

    /* chmod(90), mknodat(259), fchownat(260): read-only filesystem -> EROFS */
    r = syscall(90, "/tmp", 0777);
    CHECK("chmod nr 90 -> EROFS", r == -1 && errno == EROFS);
    r = syscall(259, AT_FDCWD, "/tmp/nr-x", 0, 0);
    CHECK("mknodat nr 259 -> EROFS", r == -1 && errno == EROFS);
    r = syscall(260, AT_FDCWD, "/tmp/nr-x", 0, 0);
    CHECK("fchownat nr 260 -> EROFS", r == -1 && errno == EROFS);

    /* mkdirat(258), unlinkat(263), renameat(264): handlers installed */
    r = syscall(258, AT_FDCWD, "/tmp/nr-test-dir", 0777);
    CHECK("mkdirat nr 258 dispatched (not ENOSYS)", !(r == -1 && errno == ENOSYS));
    (void)syscall(84, "/tmp/nr-test-dir");       /* rmdir cleanup, best effort */
    r = syscall(263, AT_FDCWD, "/tmp/nr-no-such-d", 0);
    CHECK("unlinkat nr 263 dispatched (ENOENT, not ENOSYS)", !(r == -1 && errno == ENOSYS));
    r = syscall(264, AT_FDCWD, "/tmp/nr-no-such-e", AT_FDCWD, "/tmp/nr-no-such-f");
    CHECK("renameat nr 264 dispatched (ENOENT, not ENOSYS)", !(r == -1 && errno == ENOSYS));

    /* numbers that were removed from the table must be ENOSYS */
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
