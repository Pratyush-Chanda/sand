/* ext4fs - ext4 filesystem service (Phase 4a: read-write ext4 over VirtIO block)
 *
 * Speaks the standard VFS protocol (see abi.h: VFS_OPEN/READ/WRITE/STAT/CLOSE/
 * READDIR/CREATE/UNLINK/MKDIR/RMDIR, replies via MSG_REPLY).  Data travels in
 * pages granted by the client; ext4fs copies file contents into the granted page.
 *
 * Block layer: talks to the "blkdev" service via BLK_READ/BLK_WRITE/BLK_FLUSH,
 * one ext4 block per grant (ext4 blocks are <= 4 KiB, so one page suffices).
 *
 * Supported on-disk features:
 *   - 1 KiB or 4 KiB block size
 *   - extents (depth 0 only: extent header + direct entries, no extent tree)
 *   - fallback: direct block pointers (i_block[0..11]) for non-extent inodes
 *   - directory entries (linear search, no htree)
 */
#include "ulib.h"

#define NULL ((void *)0)

/* ---- ext4 constants ------------------------------------------------------- */
#define EXT4_SUPER_MAGIC      0xEF53
#define EXT4_EXTENTS_FLAG     0x00080000   /* i_compat_flags: inode uses extents */
#define EXT4_EXT_MAGIC        0xF30A
#define EXT4_SUPER_OFFSET     1024         /* superblock lives at byte 1024 */
#define EXT4_INODE_SIZE       256

/* inode field offsets (within a 256-byte inode) */
#define I_MODE        0
#define I_SIZE        4
#define I_BLOCKS      28
#define I_FLAGS       32   /* i_flags is at offset 32 in struct ext4_inode */
#define I_BLOCK       40
#define I_EXTENT_HDR  40

/* extent header (12 bytes at I_BLOCK for extent-format inodes) */
#define EH_MAGIC      0
#define EH_ENTRIES    2
#define EH_MAX        4
#define EH_DEPTH      6
#define EH_FIRST      12

/* extent entry (12 bytes) */
#define EE_BLOCK      0
#define EE_LEN        4
#define EE_START_HI   6
#define EE_START      8
#define EE_SIZE       12

/* directory entry */
#define DE_INODE      0
#define DE_RECLEN     4
#define DE_NAMELEN    6
#define DE_FILETYPE   7
#define DE_NAME       8

/* ---- VFS protocol (uses tags from abi.h) --------------------------------- */
/* VFS_OPEN=0x100 VFS_READ=0x101 VFS_STAT=0x102 VFS_CLOSE=0x103 VFS_READDIR=0x104
 * VFS_CREATE=0x105 VFS_WRITE=0x106 VFS_TRUNCATE=0x107 VFS_UNLINK=0x108
 * VFS_RENAME=0x109 VFS_MKDIR=0x10A VFS_RMDIR=0x10B  (see abi.h) */

/* Error codes from abi.h, plus a few not defined there */
#define VFS_OK     0
#define VFS_EIO    -5
#define VFS_ENOSYS -38
#define VFS_ENOSPC -28

/* ---- block device protocol ----------------------------------------------- */
#define BLK_READ    0x400
#define BLK_WRITE   0x401
#define BLK_FLUSH   0x402
#define BLK_IDENTIFY 0x403

/* blkdev replies with the non-blocking sys_reply_simple: if ext4fs is not yet
 * in T_RECV when the reply arrives, the reply is dropped and a plain
 * sys_recv_from would block forever.  Use sys_recv_to with a timeout and
 * resend on timeout: after a dropped reply blkdev is back in its main loop
 * (T_RECV from anyone), so the resend is a rendezvous and the following
 * recv_to catches the reply.  Re-reading a block is idempotent and re-writing
 * the same block or flushing again is harmless, so retrying is safe. */
#define BLK_REQ_TIMEOUT_NS 1000000000ULL   /* 1 second */
#define BLK_REQ_RETRIES    3

/* ---- global state -------------------------------------------------------- */
static long blkdev = -1;          /* task id of the blkdev service */
static u32 block_size = 1024;     /* bytes per ext4 block */
static u64 total_blocks = 0;
static u64 first_data_block = 0;
static u32 blocks_per_group = 0;
static u32 inodes_per_group = 0;
static u32 inode_size = EXT4_INODE_SIZE;

/* One-block cache (scratch for superblock, bgdt, inode blocks, directory blocks,
 * extent tree blocks).  Not coherent across calls: every read_block call refills. */
static u64 cache_va = 0;

/* ---- helpers -------------------------------------------------------------- */
static u64 octal(const char *s, int n) {
    u64 v = 0;
    for (int i = 0; i < n && s[i] >= '0' && s[i] <= '7'; i++) v = v * 8 + (u64)(s[i] - '0');
    return v;
}

static u16 rd16(const void *p) { return *(const u16 *)p; }
static u32 rd32(const void *p) { return *(const u32 *)p; }
static u64 rd64(const void *p) { return *(const u64 *)p; }

static inline void *memcpy(void *d, const void *s, unsigned long n) {
    u8 *p = (u8 *)d; const u8 *q = (const u8 *)s;
    while (n--) *p++ = *q++;
    return d;
}

/* ---- block device -------------------------------------------------------- */
/* Issue one block request to blkdev and wait for the reply, retrying if
 * blkdev's non-blocking reply was dropped before we started waiting. */
static long blk_request(u64 tag, u64 sector, u32 sectors,
                        const void *wbuf, void *rbuf) {
    if (blkdev < 0 || !cache_va) return VFS_EIO;
    struct msg m;
    for (int attempt = 0; attempt < BLK_REQ_RETRIES; attempt++) {
        if (tag == BLK_WRITE && wbuf)
            memcpy((void *)cache_va, wbuf, block_size);
        if (sys_send_pages(blkdev, tag, sector | ((u64)sectors << 32), 0,
                           cache_va, 1, 1) < 0)
            return VFS_EIO;
        long ret = sys_recv_to(&m, blkdev, 0, 0, BLK_REQ_TIMEOUT_NS);
        if (ret >= 0) {                      /* reply delivered */
            /* blkdev returns a signed long as m.a: positive = bytes transferred,
             * 0 = flush ok, negative = error.  Interpret as signed so EINVAL/EIO
             * (huge when read as u64) are detected as failures, not success. */
            long r = (long)m.a;
            int ok = (tag == BLK_FLUSH) ? (r == 0) : (r > 0);
            if (tag == BLK_READ && rbuf && ok)
                memcpy(rbuf, (void *)cache_va, block_size);
            return ok ? VFS_OK : VFS_EIO;
        }
        /* ret == -ETIMEDOUT: reply was dropped; blkdev is idle again, resend. */
    }
    return VFS_EIO;
}

static long read_block(u64 block, void *buf) {
    u32 sectors_per_block = block_size / 512;
    u64 sector = block * (u64)sectors_per_block;
    return blk_request(BLK_READ, sector, sectors_per_block, NULL, buf);
}

/* Write one ext4 block from buf. */
static long write_block(u64 block, const void *buf) {
    u32 sectors_per_block = block_size / 512;
    u64 sector = block * (u64)sectors_per_block;
    return blk_request(BLK_WRITE, sector, sectors_per_block, buf, NULL);
}

static long flush_blocks(void) {
    return blk_request(BLK_FLUSH, 0, 1, NULL, NULL);
}

/* ---- superblock / block group ------------------------------------------- */
static long read_superblock(void) {
    long ret = read_block(1, (void *)cache_va);   /* block 1 for 1 KiB block size */
    if (ret != VFS_OK) return ret;
    u16 magic = rd16((u8 *)cache_va + 0x38);
    if (magic != EXT4_SUPER_MAGIC) return VFS_EINVAL;
    total_blocks   = rd32((u8 *)cache_va + 0x04);
    first_data_block = rd32((u8 *)cache_va + 0x14);
    blocks_per_group = rd32((u8 *)cache_va + 0x20);
    inodes_per_group = rd32((u8 *)cache_va + 0x28);
    inode_size     = rd16((u8 *)cache_va + 0x58);
    if (inode_size == 0) inode_size = EXT4_INODE_SIZE;
    u32 log_bs = rd32((u8 *)cache_va + 0x18);
    block_size = 1024 << log_bs;
    return VFS_OK;
}

static long read_bgdt(u32 group, void *buf) {
    u64 bgdt_block = first_data_block + 1;   /* block 2 for 1 KiB block size */
    return read_block(bgdt_block + group, buf);
}

/* ---- inode ---------------------------------------------------------------- */
/* Read inode `ino` into inode_buf (must be inode_size bytes). */
static long read_inode(u32 ino, void *inode_buf) {
    if (ino == 0 || ino > inodes_per_group * 256) return VFS_EINVAL; /* crude upper bound */
    u32 idx = ino - 1;
    u32 group = idx / inodes_per_group;
    u32 index = idx % inodes_per_group;

    u8 bgdt[4096];
    long ret = read_bgdt(group, bgdt);
    if (ret != VFS_OK) return ret;

    /* bg_inode_table is a u32 at offset 8 in the 32-byte group descriptor */
    u32 inode_table = rd32(bgdt + 8 + group * 32);
    u64 inode_block = (u64)inode_table + (u64)(index * inode_size) / block_size;
    u32 inode_offset = (index * inode_size) % block_size;

    u8 block_buf[4096];
    ret = read_block(inode_block, block_buf);
    if (ret != VFS_OK) return ret;

    for (u32 i = 0; i < inode_size; i++)
        ((u8 *)inode_buf)[i] = block_buf[inode_offset + i];
    return VFS_OK;
}

static int inode_uses_extents(const void *inode) {
    u32 flags = rd32((const u8 *)inode + I_FLAGS);
    return (flags & EXT4_EXTENTS_FLAG) != 0;
}

/* Resolve one logical block -> physical block using extents or direct pointers.
 * Returns physical block number, or 0 if not allocated / not found. */
static u64 block_map(const void *inode, u64 logical_block) {
    u64 size = rd64((const u8 *)inode + I_SIZE);
    if (logical_block * block_size >= size) return 0;

    if (inode_uses_extents(inode)) {
        /* extent header at I_BLOCK */
        const u8 *hdr = (const u8 *)inode + I_EXTENT_HDR;
        u16 magic = rd16(hdr + EH_MAGIC);
        u16 depth = rd16(hdr + EH_DEPTH);
        u16 entries = rd16(hdr + EH_ENTRIES);
        if (magic != EXT4_EXT_MAGIC || depth != 0) return 0;
        const u8 *entry = hdr + EH_FIRST;
        for (int i = 0; i < entries; i++) {
            u32 eblock = rd32(entry + EE_BLOCK);
            u16  elen  = rd16(entry + EE_LEN);
            u64  estart = ((u64)rd16(entry + EE_START_HI) << 32) | rd32(entry + EE_START);
            if (logical_block >= eblock && logical_block < eblock + elen)
                return estart + (logical_block - eblock);
            entry += EE_SIZE;
        }
        return 0;
    } else {
        /* direct block pointers in i_block[0..11] */
        const u32 *blocks = (const u32 *)((const u8 *)inode + I_BLOCK);
        if (logical_block < 12)
            return blocks[logical_block];
        return 0;   /* no indirect block support yet */
    }
}

/* ---- directory ----------------------------------------------------------- */
/* Read one directory entry from `block_buf` at position `pos`.
 * Fills name_buf, name_len, next_ino, file_type. Returns 0 on success, -1 at end. */
static int dir_next(const u8 *block_buf, u32 *pos, char *name_buf, u32 *name_len,
                    u32 *next_ino, u8 *file_type) {
    if (*pos + 8 > block_size) return -1;
    u32 inode_num = rd32(block_buf + *pos);
    u16 rec_len = rd16(block_buf + *pos + 4);
    if (rec_len == 0) return -1;
    u8 nlen = block_buf[*pos + 6];
    u8 ftype = block_buf[*pos + 7];
    *next_ino = inode_num;
    *file_type = ftype;
    if (inode_num != 0) {
        if (nlen > 255) nlen = 255;
        for (int i = 0; i < nlen; i++) name_buf[i] = block_buf[*pos + 8 + i];
        name_buf[nlen] = 0;
        *name_len = nlen;
    } else {
        *name_len = 0;
        name_buf[0] = 0;
    }
    *pos += rec_len;
    return 0;
}

/* Look up `name` inside directory inode. Returns inode number or 0. */
static u32 dir_find(const void *inode, const char *name) {
    u64 size = rd64((const u8 *)inode + I_SIZE);
    u64 logical = 0;
    u8 block_buf[4096];
    while (logical * block_size < size) {
        u64 phys = block_map(inode, logical);
        if (!phys) { logical++; continue; }
        long ret = read_block(phys, block_buf);
        if (ret != VFS_OK) return 0;
        u32 pos = 0;
        while (pos < block_size) {
            char dname[256]; u32 dlen, ino; u8 ftype;
            if (dir_next(block_buf, &pos, dname, &dlen, &ino, &ftype) < 0) break;
            if (ino != 0 && dlen > 0) {
                int match = 1;
                for (u32 i = 0; name[i] || i < dlen; i++) {
                    if (name[i] != dname[i]) { match = 0; break; }
                }
                if (match) return ino;
            }
        }
        logical++;
    }
    return 0;
}

#define EXT4_ROOT_INO 2

/* Resolve a path (relative to root) to an inode number. Returns ino or 0. */
static u32 path_resolve(const char *path) {
    while (*path == '/') path++;
    if (!*path) return EXT4_ROOT_INO;   /* root */
    u32 dir_ino = EXT4_ROOT_INO;
    char name[256];
    while (*path) {
        u32 ni = 0;
        while (*path && *path != '/') { if (ni < 255) name[ni++] = *path; path++; }
        name[ni] = 0;
        while (*path == '/') path++;
        if (!ni) continue;
        u8 inode[EXT4_INODE_SIZE];
        if (read_inode(dir_ino, inode) != VFS_OK) return 0;
        dir_ino = dir_find(inode, name);
        if (!dir_ino) return 0;
    }
    return dir_ino;
}

/* ---- VFS request handlers ----------------------------------------------- */

static long do_open(u64 path_va, u64 path_len, u64 *extra) {
    char path[256];
    if (path_len > 255) return VFS_ENAMETOOLONG;
    for (u64 i = 0; i < path_len; i++) path[i] = ((const char *)path_va)[i];
    path[path_len] = 0;
    u32 ino = path_resolve(path);
    if (!ino) return VFS_ENOENT;
    u8 inode[EXT4_INODE_SIZE];
    if (read_inode(ino, inode) != VFS_OK) return VFS_EIO;
    *extra = rd64((u8 *)inode + I_SIZE);   /* file size */
    return (long)ino;                      /* handle = inode number */
}

static long do_read(u64 handle, u64 len, u64 off, void *buf) {
    u32 ino = (u32)handle;
    u8 inode[EXT4_INODE_SIZE];
    if (read_inode(ino, inode) != VFS_OK) return VFS_EIO;
    u64 size = rd64((u8 *)inode + I_SIZE);
    if (off >= size) return 0;
    if (len > size - off) len = size - off;

    u64 copied = 0;
    while (copied < len) {
        u64 logical_block = (off + copied) / block_size;
        u32 block_off = (u32)((off + copied) % block_size);
        u64 phys = block_map(inode, logical_block);
        if (!phys) {   /* hole: zeros */
            u64 chunk = block_size - block_off;
            if (chunk > len - copied) chunk = len - copied;
            for (u64 i = 0; i < chunk; i++) ((u8 *)buf)[copied + i] = 0;
            copied += chunk;
            continue;
        }
        u8 block_buf[4096];
        long ret = read_block(phys, block_buf);
        if (ret != VFS_OK) return VFS_EIO;
        u64 chunk = block_size - block_off;
        if (chunk > len - copied) chunk = len - copied;
        for (u64 i = 0; i < chunk; i++)
            ((u8 *)buf)[copied + i] = block_buf[block_off + i];
        copied += chunk;
    }
    return (long)copied;
}

static long do_stat(u64 path_va, u64 path_len, u64 *extra) {
    char path[256];
    if (path_len > 255) return VFS_EINVAL;
    for (u64 i = 0; i < path_len; i++) path[i] = ((const char *)path_va)[i];
    path[path_len] = 0;
    u32 ino = path_resolve(path);
    if (!ino) return VFS_ENOENT;
    u8 inode[EXT4_INODE_SIZE];
    if (read_inode(ino, inode) != VFS_OK) return VFS_EIO;
    u32 mode = rd16((u8 *)inode + I_MODE);
    u32 size = (u32)rd64((u8 *)inode + I_SIZE);
    int kind = (mode & 0xF000) == 0x4000 ? VFS_DIR : VFS_FILE;
    *extra = (u64)kind | ((u64)mode << 8);
    return (long)size;
}

static long do_readdir(u64 handle, u64 index, void *page, u64 *extra) {
    u32 ino = (u32)handle;
    u8 inode[EXT4_INODE_SIZE];
    if (read_inode(ino, inode) != VFS_OK) return VFS_EIO;
    u64 size = rd64((u8 *)inode + I_SIZE);
    u64 logical = 0;
    u8 block_buf[4096];
    u64 count = 0;
    while (logical * block_size < size) {
        u64 phys = block_map(inode, logical);
        if (!phys) { logical++; continue; }
        long ret = read_block(phys, block_buf);
        if (ret != VFS_OK) return VFS_EIO;
        u32 pos = 0;
        while (pos < block_size) {
            char dname[256]; u32 dlen, ino2; u8 ftype;
            if (dir_next(block_buf, &pos, dname, &dlen, &ino2, &ftype) < 0) break;
            if (ino2 == 0) continue;
            if (count == index) {
                u32 n = dlen > 4095 ? 4095 : dlen;
                for (u32 i = 0; i < n; i++) ((char *)page)[i] = dname[i];
                ((char *)page)[n] = 0;
                *extra = (u64)(ftype == 2 ? VFS_DIR : VFS_FILE);
                return 0;
            }
            count++;
        }
        logical++;
    }
    return VFS_ENOENT;
}

static long do_create(u64 path_va, u64 path_len, u32 mode, u64 *extra) {
    /* Simplified: create is not supported on ext4 yet (no block allocation).
     * Return EROFS for now; the ramfs server handles writable files. */
    (void)path_va; (void)path_len; (void)mode; (void)extra;
    return VFS_EROFS;
}

static long do_write(u64 handle, u64 len, u64 off, const void *buf) {
    u32 ino = (u32)handle;
    u8 inode[EXT4_INODE_SIZE];
    if (read_inode(ino, inode) != VFS_OK) return VFS_EIO;
    u64 size = rd64((u8 *)inode + I_SIZE);
    u64 new_size = off + len;
    if (new_size > size) new_size = size;   /* no allocation: cannot grow */
    if (off >= size) return 0;

    u64 written = 0;
    while (written < len) {
        u64 logical_block = (off + written) / block_size;
        u32 block_off = (u32)((off + written) % block_size);
        u64 phys = block_map(inode, logical_block);
        if (!phys) {   /* hole: skip */
            u64 chunk = block_size - block_off;
            if (chunk > len - written) chunk = len - written;
            written += chunk;
            continue;
        }
        u8 block_buf[4096];
        long ret = read_block(phys, block_buf);
        if (ret != VFS_OK) return VFS_EIO;
        u64 chunk = block_size - block_off;
        if (chunk > len - written) chunk = len - written;
        for (u64 i = 0; i < chunk; i++)
            block_buf[block_off + i] = ((const u8 *)buf)[written + i];
        ret = write_block(phys, block_buf);
        if (ret != VFS_OK) return VFS_EIO;
        written += chunk;
    }
    return (long)written;
}

static long do_truncate(u64 path_va, u64 path_len, u64 len) {
    (void)path_va; (void)path_len; (void)len;
    return VFS_EROFS;   /* not implemented: no block allocation */
}

static long do_unlink(u64 path_va, u64 path_len) {
    (void)path_va; (void)path_len;
    return VFS_EROFS;
}

static long do_rename(u64 path_va, u64 old_len, u64 new_len) {
    (void)path_va; (void)old_len; (void)new_len;
    return VFS_EROFS;
}

static long do_mkdir(u64 path_va, u64 path_len, u32 mode) {
    (void)path_va; (void)path_len; (void)mode;
    return VFS_EROFS;
}

static long do_rmdir(u64 path_va, u64 path_len) {
    (void)path_va; (void)path_len;
    return VFS_EROFS;
}

/* ---- entry point -------------------------------------------------------- */
void _start(u64 arg0, u64 arg1) {
    long console = ns_lookup("console");
    blkdev = ns_lookup("blkdev");

    if (blkdev < 0) {
        if (console > 0) print16(console, "[ext4fs] blkdev not found\n");
        sys_exit();
    }
    if (console > 0) print16(console, "[ext4fs] starting\n");

    /* Allocate cache buffer (one page) */
    cache_va = (u64)sys_mmap(0, 1, 1);
    if (!cache_va) {
        if (console > 0) print16(console, "[ext4fs] mmap failed\n");
        sys_exit();
    }

    /* Read superblock */
    long ret = read_superblock();
    if (ret != VFS_OK) {
        if (console > 0) print16(console, "[ext4fs] superblock read failed\n");
        sys_exit();
    }
    if (console > 0) print16(console, "[ext4fs] mounted\n");

    /* Register as ext4fs service */
    ns_register("ext4fs");
    sys_watch();                                     /* hear about clients that die */

    /* Receive window: grants from clients (e.g. path pages from VFS) are
     * mapped here.  Must be set before sys_recv_win so map_grant() can map
     * sender pages into ext4fs's address space.  Without a window, m.map_va
     * would be 0 and any granted data would be unreachable. */
    u64 window = (u64)sys_mmap(0, 1, PROT_WRITE);
    if (!window) {
        if (console > 0) print16(console, "[ext4fs] window mmap failed\n");
        sys_exit();
    }

    for (;;) {
        struct msg m;
        sys_recv_win(&m, window, 1);

        long result = VFS_EINVAL;
        u64 extra = 0;

        switch (m.tag) {
        case VFS_OPEN:
            result = do_open(m.map_va, m.a, &extra);
            break;
        case VFS_READ:
            /* VFS packs handle in low 16 bits and len in bits 16..31 (see vfs.c do_read);
             * extracting the full 32 bits as the handle would pass handle|len<<16 to
             * read_inode and fail with EINVAL. */
            result = do_read(m.a & 0xFFFF, m.a >> 16, m.b, (void *)m.map_va);
            break;
        case VFS_STAT:
            result = do_stat(m.map_va, m.a, &extra);
            break;
        case VFS_READDIR:
            result = do_readdir(m.a, m.b, (void *)m.map_va, &extra);
            break;
        case VFS_CREATE:
            result = do_create(m.map_va, m.a & 0xFFFF, (u32)(m.a >> 16), &extra);
            break;
        case VFS_WRITE:
            result = do_write(m.a & 0xFFFFFFFFULL, m.a >> 16, m.b, (const void *)m.map_va);
            break;
        case VFS_TRUNCATE:
            result = do_truncate(m.map_va, m.a, m.b);
            break;
        case VFS_UNLINK:
            result = do_unlink(m.map_va, m.a);
            break;
        case VFS_RENAME:
            result = do_rename(m.map_va, m.a & 0xFFFF, m.a >> 16);
            break;
        case VFS_MKDIR:
            result = do_mkdir(m.map_va, m.a & 0xFFFF, (u32)(m.a >> 16));
            break;
        case VFS_RMDIR:
            result = do_rmdir(m.map_va, m.a);
            break;
        default:
            result = VFS_ENOSYS;
            break;
        }

        sys_send(m.from, MSG_REPLY, (u64)result, extra);
    }
}
