#ifndef ABI_H
#define ABI_H
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

/* syscalls (int 0x80, number in rax) */
enum {
    /* rdi=dest rsi=tag rdx=a r10=b r8=grant_va r9=grant_pages|GRANT_WRITE  -> rax = 0 / -1 */
    SYS_SEND   = 1,
    /* rdi=window_va rsi=window_pages
     *  -> rax=from rdi=tag rsi=a rdx=b r8=mapped_va r9=mapped_pages       */
    SYS_RECV   = 2,
    SYS_EXIT   = 3,
    /* rdi=name rsi=flags rdx=arg0 r10=arg1                                -> task id / -1 */
    SYS_SPAWN  = 4,
    /* rdi=addr_hint (0 = anywhere) rsi=pages rdx=prot                     -> va / -1 */
    SYS_MMAP   = 5,
    /* rdi=va rsi=pages                                                    -> 0 / -1 */
    SYS_MUNMAP = 6,
    /* privileged (SPAWN_INITRD): map the initrd read-only      -> rax = va, rdx = size / -1 */
    SYS_INITRD_MAP = 7,
    /* SPAWN_PROCMGR only: build a task piece by piece (the process manager's tools) */
    SYS_TASK_CREATE  = 8,    /* rdi=name                                  -> tid / -1 (empty address space) */
    SYS_TASK_MAP     = 9,    /* rdi=tid rsi=dst_va rdx=src_va r10=pages r8=prot -> 0 / -1 (shares frames) */
    SYS_TASK_START   = 10,   /* rdi=tid rsi=entry rdx=rsp r10=arg0 r8=arg1 r9=flags -> 0 / -1 */
    SYS_TASK_DESTROY = 11,   /* rdi=tid (only while still unstarted)      -> 0 / -1 */
    /* any task: receive MSG_TASK_DIED notifications from the kernel       -> 0 */
    SYS_WATCH        = 12,
    /* SPAWN_LINUX only (the Linux personality server) - all take the client task id in rdi:  */
    SYS_LX_GETREGS = 13,     /* rsi=buf (struct lx_regs, 80 bytes)                -> 0 / -1   */
    SYS_LX_COPY    = 14,     /* rsi=client_va rdx=server_va r10=len r8=dir(0 from client, 1 to) -> bytes / -1 */
    SYS_LX_SETREGS = 15,     /* rsi=buf (struct lx_regs, 80 bytes)                -> 0 / -1   */
    SYS_LX_REPLY   = 16,     /* rsi=return value: resumes the client              -> 0 / -1   */
    SYS_LX_MAP     = 17,     /* rsi=client_va rdx=server_va r10=pages r8=prot     -> 0 / -1   */
    SYS_LX_UNMAP   = 18,     /* rsi=client_va rdx=pages                           -> 0 / -1   */
    SYS_LX_SETFS   = 19,     /* rsi=fs base (thread pointer)                      -> 0 / -1   */
    SYS_LX_KILL    = 20,     /*                                                   -> 0 / -1   */
    /* SPAWN_IO only: hardware interrupts as messages (MSG_IRQ from KERNEL_FROM, a = irq) */
    SYS_IRQ_REGISTER = 21,   /* rdi=irq (only 4, the serial port, for now)        -> 0 / -1   */
    SYS_IRQ_ACK      = 22,   /* rdi=irq: unmask it again after draining the device -> 0 / -1  */
    /* Linux server: process creation */
    SYS_LX_FORK      = 23,   /* rdi=client rsi=child stack (0 = same)      -> child task id / -1 */
    SYS_LX_EXEC      = 24,   /* rdi=client rsi=new task (from procmgr) rdx=entry r10=rsp -> 0 / -1;
                                swaps the new task's address space into the client and resumes it */
    /* process manager: hand an unstarted task over to the Linux server (for exec) */
    SYS_TASK_GIVE    = 25,   /* rdi=tid rsi=new owner (needs SPAWN_LINUX)  -> 0 / -1 */
    /* time (any task) */
    SYS_CLOCK        = 26,   /* rdi=0 realtime (UTC) / 1 monotonic            -> nanoseconds since 1970 / boot */
    SYS_TIMER_SET    = 27,   /* rdi=deadline in monotonic ns (0 = cancel): one timer per task; when it is due the
                                task gets MSG_TIMER at its next receive-from-anyone  -> 0 */
    /* non-blocking reply (L4-style): only delivers if dest is in T_RECV waiting for this sender.
     * Returns 0 on success, -1 if dest not ready. Does not block. -> 0 / -1 */
    SYS_REPLY        = 28,   /* rdi=dest rsi=tag rdx=a r10=b r8=grant_va r9=grant_pages|GRANT_WRITE */
    /* send/recv with timeout: rdi=dest (send) or window_va (recv), rsi=tag/pages, rdx=a/from,
     * r10=b, r8=grant_va/window_pages, r9=grant_pages|GRANT_WRITE | (timeout_ns << 32)
     * If timeout_ns != 0 and expires, rax = -ETIMEDOUT (-110) instead of blocking. */
    SYS_SEND_TO      = 29,
    SYS_RECV_TO      = 30,
    SYS_MAP_PHYS     = 31,   /* rdi=phys_addr rsi=va_hint rdx=pages r10=prot -> va / -1 (SPAWN_IO only) */
    SYS_VIRTIO_BLK_BAR = 32, /* -> rax = BAR address (0 if no device) */
    SYS_VIRTIO_BLK_LEGACY = 33, /* -> rax = 1 if legacy, 0 if modern */
    /* SPAWN_BLK only: block device operations */
    SYS_BLK_READ   = 34,     /* rdi=sector rsi=buf rdx=sectors -> bytes read / -err */
    SYS_BLK_WRITE  = 35,     /* rdi=sector rsi=buf rdx=sectors -> bytes written / -err */
    SYS_BLK_FLUSH  = 36,     /* -> 0 / -err */
    SYS_BLK_IDENTIFY = 37,   /* rdi=buf (struct blk_identify*) -> 0 / -err */
};
enum { SPAWN_IO = 1,                   /* grant IOPL=3 (only privileged tasks may ask)   */
       SPAWN_INITRD = 2,               /* may call SYS_INITRD_MAP (the VFS server)        */
       SPAWN_PROCMGR = 4,              /* may call SYS_TASK_* (the process manager)       */
       SPAWN_LINUX = 8,                /* may call SYS_LX_* (the Linux personality server) */
       SPAWN_WATCH = 16,               /* may call SYS_WATCH (receive death notifications) */
       SPAWN_BLK = 32 };               /* may access block devices (the blkdev service)   */
#define START_LINUX(server_id) (((u64)(server_id) + 1) << 8)   /* SYS_TASK_START flag: run under that server */
enum { PROT_WRITE = 1 };
#define GRANT_WRITE (1ULL << 32)       /* in r9 of SYS_SEND: map the pages writable */

enum { MSG_PRINT = 1, MSG_ADD = 2, MSG_MUL = 3, MSG_REPLY = 4,
       MSG_PRINT_PAGE = 5 };           /* a = byte count, pages arrive via a grant */

#define KERNEL_FROM 0xFFFFFFFFULL      /* "sender" of kernel notifications */
enum { MSG_TASK_DIED = 0x7F00,         /* from=KERNEL_FROM, a = id of the task that died */
       MSG_LX_SYSCALL = 0x7F01,        /* from=KERNEL_FROM, a = client task id, b = syscall number */
       MSG_IRQ = 0x7F02,               /* from=KERNEL_FROM, a = interrupt number */
       MSG_LX_NEWPROC = 0x7F03,        /* from=KERNEL_FROM, a = new Linux task id, b = end of its image */
       MSG_TIMER = 0x7F04 };           /* from=KERNEL_FROM: the task's timer is due */

/* console protocol, input side (output is MSG_PRINT / MSG_PRINT_PAGE) */
enum { CON_LINEWAIT = 0x500,  /* wait until a line was typed                  -> length, -1 = EOF  */
       CON_LINEGET,           /* grant=RW page: take the line (with its '\n') -> length               */
       CON_HALT,              /* power the machine off                                              */
       CON_SIGINT = 0x510 };  /* send SIGINT to foreground process group */

/* a Linux client's registers at the moment of its `syscall` instruction */
struct lx_regs { u64 nr, a0, a1, a2, a3, a4, a5, rip, rsp, rflags; };


/* name service: lives in init, which is always task 0 */
#define NS_TASK 0
enum { NS_REGISTER = 0x200,   /* a,b = name (16 chars) -> 0 / -1. A task may only claim its own program
                                 name, compared as its 16-byte packed form (the kernel refuses any other
                                 claim), and init binds the core service names to the servers it starts.
                                 A name that is taken is never given to a different task; the owner may
                                 register it again (idempotent). init watches for deaths and releases a
                                 name when its owner dies, so a restarted server can take it back. */
       NS_LOOKUP };           /* a,b = name; waits until registered -> task id    */

/* process manager protocol */
enum { PM_SPAWN = 0x300,      /* programs from /bin                                  */
       PM_SPAWN_LINUX = 0x301,   /* Linux programs from /linux, run under the Linux server */
       PM_EXEC_LINUX = 0x302 };  /* Linux server only: build (not start) an image for execve. a = argc | envc<<16,
                                    grant = RW page: 64-byte header (out: tid, entry, rsp, image_end), then the
                                    NUL-separated strings: path, argv..., envp...                -> 0 / -errno */    /* a=name_len b=arg0|arg1<<32, grant=name page -> task id / -err */

/* VFS protocol: requests carry a path in a granted page; replies are MSG_REPLY with
 * a = result (negative = error), b = extra. */
enum { VFS_OPEN = 0x100,     /* a=path_len, grant=path page          -> handle, b=size      */
       VFS_READ,             /* a=handle|len<<16, b=offset, grant=RW buffer -> bytes read    */
       VFS_STAT,             /* a=path_len, grant=path page          -> size, b=type | mode<<8 | mtime<<24 */
       VFS_CLOSE,            /* a=handle                             -> 0                   */
       VFS_READDIR,          /* a=handle, b=index, grant=RW page     -> 0, b=type; name written to page */
       /* writable filesystem extensions (ramfs) */
       VFS_CREATE,           /* a=path_len|mode<<16, grant=path page -> handle, b=0         */
       VFS_WRITE,            /* a=handle|len<<16, b=offset, grant=RW buffer -> bytes written */
       VFS_TRUNCATE,         /* a=path_len, b=length, grant=path page -> 0                   */
       VFS_UNLINK,           /* a=path_len, grant=path page          -> 0                   */
       VFS_RENAME,           /* a=old_path_len|new_path_len<<16, grant=page with old\0new -> 0 */
       VFS_MKDIR,            /* a=path_len|mode<<16, grant=path page -> 0                   */
       VFS_RMDIR,            /* a=path_len, grant=path page          -> 0                   */
	       /* mount: a=path_len, b=service task id, grant=path page -> 0 */
	       VFS_MOUNT };          /* a=path_len, grant=path page          -> 0                   */
enum { VFS_FILE = 1, VFS_DIR = 2 };
enum { VFS_ENOENT = -2, VFS_EBADF = -9, VFS_EINVAL = -22, VFS_ENOMEM = -12,
       VFS_EEXIST = -17, VFS_ENOTEMPTY = -39, VFS_EISDIR = -21, VFS_ENOTDIR = -20,
       VFS_EROFS = -30, VFS_EPERM = -1, VFS_ENAMETOOLONG = -36 };

/* block device protocol (blkdev service) */
enum { BLK_READ = 0x400,        /* a=sector|count<<32, b=0, grant=RW buffer -> bytes read  */
       BLK_WRITE,               /* a=sector|count<<32, b=0, grant=RW buffer -> bytes written */
       BLK_FLUSH,               /* a=0, b=0 -> 0 on success */
       BLK_IDENTIFY };          /* a=0, b=0, grant=RW page -> fills in identify struct */
enum { BLK_IDENT_CAPACITY = 0,  /* u64: total sectors */
       BLK_IDENT_BLK_SIZE = 8,  /* u32: block size in bytes */
       BLK_IDENT_SIZE_MAX = 12, /* u32: max transfer size in sectors */
       BLK_IDENT_SEG_MAX = 16 }; /* u32: max segments */

/* kernel syscall block identify structure (matches userspace) */
struct blk_identify {
    u64 capacity;
    u32 blk_size;
    u32 size_max;
    u32 seg_max;
};

/* user address space layout */
#define UVIRT_CODE_BASE 0x40000000ULL  /* ELF images load in [1 GiB, 1.25 GiB)   */
#define UVIRT_MMAP_BASE 0x50000000ULL  /* mmap + received grants: [1.25 GiB, 2 GiB - 16 MiB) */
#define UVIRT_MMAP_END  0x7F000000ULL
#define UVIRT_STACK_TOP 0x80000000ULL

/* Linux signal constants (x86-64) */
#define SIG_DFL  0
#define SIG_IGN  1

#define SIGHUP    1
#define SIGINT    2
#define SIGQUIT   3
#define SIGILL    4
#define SIGTRAP   5
#define SIGABRT   6
#define SIGBUS    7
#define SIGFPE    8
#define SIGKILL   9
#define SIGUSR1  10
#define SIGSEGV  11
#define SIGUSR2  12
#define SIGPIPE  13
#define SIGALRM  14
#define SIGTERM  15
#define SIGSTKFLT 16
#define SIGCHLD  17
#define SIGCONT  18
#define SIGSTOP  19
#define SIGTSTP  20
#define SIGTTIN  21
#define SIGTTOU  22
#define SIGURG   23
#define SIGXCPU  24
#define SIGXFSZ  25
#define SIGVTALRM 26
#define SIGPROF  27
#define SIGWINCH 28
#define SIGIO    29
#define SIGPWR   30
#define SIGSYS   31
#define SIGRTMIN 32
#define SIGRTMAX 64

#define SA_NOCLDSTOP  0x00000001
#define SA_NOCLDWAIT  0x00000002
#define SA_SIGINFO    0x00000004
#define SA_ONSTACK    0x00000800
#define SA_RESTART    0x00001000
#define SA_NODEFER    0x00004000
#define SA_RESETHAND  0x00008000
#define SA_NOMASK     SA_NODEFER
#define SA_ONESHOT    SA_RESETHAND

#define SIG_BLOCK     0
#define SIG_UNBLOCK   1
#define SIG_SETMASK   2

#define NSIG 64

#endif
