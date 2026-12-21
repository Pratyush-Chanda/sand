/* file-test.c - open(O_CREAT) on ramfs.
 *
 * Checks that creating a file with O_CREAT on a ramfs-backed path
 * (/tmp, /var, /home, /root) works: create, write, read back, truncate,
 * and that creation is rejected on the read-only initrd (EROFS) and that
 * opening without O_CREAT still reports ENOENT for a missing path.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); if (!ok_) fails++; \
    printf("[file] %-34s %s\n", name, ok_ ? "ok" : "FAILED"); } while (0)

int main(void) {
    char buf[32];
    long r;
    int fd;

    /* ramfs only creates "/" at init; make /tmp exist so the O_CREAT tests
     * have a parent directory. mkdir is harmless if /tmp already exists. */
    (void)mkdir("/tmp", 0755);

    /* 1: create a new file in ramfs with O_CREAT */
    fd = open("/tmp/ft-new", O_CREAT | O_WRONLY, 0644);
    CHECK("open O_CREAT /tmp/ft-new creates", fd >= 0);
    if (fd >= 0) close(fd);

    /* 2: write then read back the content */
    fd = open("/tmp/ft-new", O_WRONLY);
    CHECK("open /tmp/ft-new for write", fd >= 0);
    if (fd >= 0) {
        const char *msg = "file-test content";
        r = write(fd, msg, strlen(msg));
        CHECK("write /tmp/ft-new", r == (long)strlen(msg));
        close(fd);
    }
    fd = open("/tmp/ft-new", O_RDONLY);
    CHECK("reopen /tmp/ft-new read-only", fd >= 0);
    if (fd >= 0) {
        r = read(fd, buf, sizeof buf - 1);
        CHECK("read /tmp/ft-new", r > 0);
        if (r > 0) buf[r] = 0;
        CHECK("content matches", r > 0 && strcmp(buf, "file-test content") == 0);
        close(fd);
    }

    /* 3: O_TRUNC replaces content */
    fd = open("/tmp/ft-new", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    CHECK("open O_TRUNC /tmp/ft-new", fd >= 0);
    if (fd >= 0) {
        const char *shortm = "short";
        r = write(fd, shortm, strlen(shortm));
        CHECK("write short content", r == (long)strlen(shortm));
        close(fd);
    }
    fd = open("/tmp/ft-new", O_RDONLY);
    if (fd >= 0) {
        r = read(fd, buf, sizeof buf - 1);
        if (r > 0) buf[r] = 0;
        CHECK("O_TRUNC shortened content", r > 0 && strcmp(buf, "short") == 0);
        close(fd);
    }

    /* 4: O_CREAT on the read-only initrd is rejected with EROFS */
    fd = open("/etc/motd", O_CREAT | O_WRONLY, 0644);
    CHECK("open O_CREAT /etc/motd -> EROFS", fd == -1 && errno == EROFS);

    /* 5: opening without O_CREAT reports ENOENT for a missing ramfs path */
    fd = open("/tmp/ft-missing", O_RDONLY);
    CHECK("open missing /tmp/ft-missing -> ENOENT", fd == -1 && errno == ENOENT);

    /* cleanup */
    (void)unlink("/tmp/ft-new");

    if (fails) {
        printf("[file] %d FAILURES\n", fails);
        return 1;
    }
    printf("[file] all passed\n");
    return 0;
}
