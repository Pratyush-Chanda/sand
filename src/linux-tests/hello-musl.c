/* A real program built against musl libc (static). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    printf("[musl] hello: argc=%d argv0=%s\n", argc, argv[0]);
    char *small = malloc(1000);
    char *big = malloc(1 << 20);                 /* large: goes through mmap */
    if (!small || !big) { printf("[musl] malloc failed\n"); return 1; }
    memset(small, 1, 1000);
    memset(big, 2, 1 << 20);
    printf("[musl] malloc ok: %d %d\n", small[999], big[(1 << 20) - 1]);
    free(big);
    free(small);
    return 0;
}
