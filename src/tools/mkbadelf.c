/* mkbadelf - build the broken ELF images the S13 regression test loads.
 *
 * These are not programs: they are deliberately malformed images that a loader has to
 * refuse. The bytes are written out one by one (little endian) so the result does not
 * depend on the host's struct layout, padding or endianness.
 *
 *   bad-big   one PT_LOAD of 256 MiB at the code base. It is far bigger than any image
 *             this system can hold, and before the fix only the scratch mmap failing
 *             kept it from being loaded (that failure is a memory error, not a
 *             rejection of the image).
 *   bad-wrap  one normal segment plus one whose vaddr is near 2^64. "vaddr + memsz"
 *             wraps around, so a loader that adds the two without bounding vaddr first
 *             lets the segment through and maps it outside the code window.
 *
 * usage: mkbadelf <directory>        (writes bad-big and bad-wrap there) */
#include <stdio.h>
#include <string.h>

#define EHDR 64
#define PHDR 56
#define PT_LOAD 1
#define PF_X 1
#define PF_W 2

static void put16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
}
static void put32(unsigned char *p, unsigned long v) {
    for (int i = 0; i < 4; i++) p[i] = (unsigned char)((v >> (8 * i)) & 0xFF);
}
static void put64(unsigned char *p, unsigned long long v) {
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)((v >> (8 * i)) & 0xFF);
}

/* an ELF64 header: ET_EXEC, x86-64, phnum program headers right after it */
static void ehdr(unsigned char *e, unsigned long long entry, unsigned phnum) {
    memset(e, 0, EHDR);
    e[0] = 0x7F; e[1] = 'E'; e[2] = 'L'; e[3] = 'F';
    e[4] = 2;                                     /* 64-bit */
    e[5] = 1;                                     /* little endian */
    e[6] = 1;                                     /* version */
    put16(e + 16, 2);                             /* e_type: ET_EXEC */
    put16(e + 18, 62);                            /* e_machine: x86-64 */
    put32(e + 20, 1);                             /* e_version */
    put64(e + 24, entry);                         /* e_entry */
    put64(e + 32, EHDR);                          /* e_phoff */
    put64(e + 40, 0);                             /* e_shoff */
    put32(e + 48, 0);                             /* e_flags */
    put16(e + 52, EHDR);                          /* e_ehsize */
    put16(e + 54, PHDR);                          /* e_phentsize */
    put16(e + 56, phnum);                         /* e_phnum */
    put16(e + 58, 64);                            /* e_shentsize */
    put16(e + 60, 0);                             /* e_shnum */
    put16(e + 62, 0);                             /* e_shstrndx */
}

/* one program header */
static void phdr(unsigned char *p, unsigned flags, unsigned long long off,
                 unsigned long long vaddr, unsigned long long filesz,
                 unsigned long long memsz) {
    put32(p, PT_LOAD);                            /* p_type */
    put32(p + 4, flags);                          /* p_flags */
    put64(p + 8, off);                            /* p_offset */
    put64(p + 16, vaddr);                         /* p_vaddr */
    put64(p + 24, vaddr);                         /* p_paddr */
    put64(p + 32, filesz);                        /* p_filesz */
    put64(p + 40, memsz);                         /* p_memsz */
    put64(p + 48, 0x1000);                        /* p_align */
}

static int write_file(const char *path, unsigned char *buf, long len) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return -1; }
    long n = (long)fwrite(buf, 1, (size_t)len, f);
    fclose(f);
    if (n != len) { fprintf(stderr, "%s: short write\n", path); return -1; }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: mkbadelf <directory>\n"); return 1; }
    char path[512];

    /* bad-big: one 256 MiB segment at the code base, entry inside it */
    {
        unsigned char buf[4096];
        memset(buf, 0xCC, sizeof buf);
        ehdr(buf, 0x40000000ULL, 1);
        phdr(buf + EHDR, PF_X | PF_W, 0, 0x40000000ULL, 0x1000, 0x10000000ULL);
        snprintf(path, sizeof path, "%s/bad-big", argv[1]);
        if (write_file(path, buf, (long)sizeof buf) < 0) return 1;
    }

    /* bad-wrap: a good segment, then one whose vaddr wraps the sum around */
    {
        unsigned char buf[8192];
        memset(buf, 0xCC, sizeof buf);
        ehdr(buf, 0x40000000ULL, 2);
        phdr(buf + EHDR, PF_X, 0, 0x40000000ULL, 0x1000, 0x1000);
        phdr(buf + EHDR + PHDR, PF_W, 0x1000, 0xFFFFFFFFFFFFF000ULL, 0x1000, 0x1000);
        snprintf(path, sizeof path, "%s/bad-wrap", argv[1]);
        if (write_file(path, buf, (long)sizeof buf) < 0) return 1;
    }
    return 0;
}
