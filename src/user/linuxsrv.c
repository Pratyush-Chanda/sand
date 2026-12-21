/* linuxsrv - the Linux personality. A Linux program runs as an ordinary task; each `syscall`
 * it executes is parked by the kernel and handed to this server, which carries it out using
 * the kernel's SYS_LX_* calls (read/write the client's memory, map pages into it) and the other
 * servers (the VFS for files), then resumes the client with the result.
 *
 * Files: each process has a table of file descriptors; descriptors point into one shared table
 * of open files (so dup() shares an offset, as POSIX says). The filesystem is read-only. */
#include "vfsc.h"

enum { EPERM = 1, ENOENT = 2, ESRCH = 3, E2BIG = 7, ENOEXEC = 8, EBADF = 9, ECHILD = 10, EAGAIN = 11,
       ENOMEM = 12, EACCES = 13, EFAULT = 14, ENODEV = 19, ENOTDIR = 20, EISDIR = 21, EINVAL = 22,
       ENFILE = 23, EMFILE = 24, ENOTTY = 25, ESPIPE = 29, EROFS = 30, EPIPE = 32, ERANGE = 34,
       ENAMETOOLONG = 36, ENOSYS = 38, EEXIST = 17 };
#define NOREPLY (-0x7FFF0000L)             /* handler result: the client stays parked (blocked or replaced) */
enum { MAP_FIXED = 0x10, MAP_ANONYMOUS = 0x20 };
enum { AT_FDCWD = -100, AT_EMPTY_PATH = 0x1000 };
#define BRK_LIMIT UVIRT_MMAP_BASE          /* the heap grows up from the image, below the mmap area */

#define LINEMAX 256
#define PATHMAX 200
#define MAXFD   32
#define MAXOF   128
#define MAXPIPE 16
#define PIPEBUF 4096
enum { OF_NONE, OF_CONIN, OF_CONOUT, OF_FILE, OF_DIR, OF_NULL, OF_ZERO, OF_PIPE_R, OF_PIPE_W };
enum { N_FILE = 1, N_DIR = 2, N_CHR = 3, N_FIFO = 4 };
enum { BLK_NONE, BLK_PIPE_READ, BLK_PIPE_WRITE, BLK_WAIT, BLK_SLEEP };

struct ofile {                              /* an open file description */
    int refs, kind, fs;                     /* fs: 0=vfs, 1=ramfs */
    long vh;                                /* VFS handle (files and directories) */
    u64 off, size, ino, dir_idx, mtime;
    u32 mode;
    char path[PATHMAX];
};

/* Signal handling - constants from abi.h */
struct sigaction {
    u64 sa_handler;
    u64 sa_mask;
    int sa_flags;
    u64 sa_restorer;
};

struct sigframe {
    u64 rdi, rsi, rdx, rcx, r8, r9;
    u64 rax, rbx, rbp, r10, r11, r12, r13, r14, r15;
    u64 rip, rsp, rflags;
    u64 sig;
    u64 sigmask;
    u64 handler;
    u64 restorer;
};

struct proc {
    int used;
    u64 brk_start, brk_mapped_end, brk_cur, mmap_next;
    int fd[MAXFD];                          /* index into ofiles[], or -1 */
    char cwd[PATHMAX];
    char inbuf[LINEMAX];                    /* the rest of the last line read from the keyboard */
    int in_pos, in_len;
    int parent;                             /* the Linux process that forked us, or -1 */
    int pgrp;                               /* process group ID */
    int session;                            /* session ID (for job control) */
    int tty_pgrp;                           /* foreground process group on controlling tty */
    u8 cloexec[MAXFD];                      /* close-on-exec flag per descriptor */
    int exited, exit_status;                /* exit_group() called: wait4 status; else we were killed by a fault */
    int stopped;                            /* stopped by job control signal (SIGSTOP, SIGTSTP, etc.) */
    int blk, blk_of;                        /* parked in the server: what for, and which open file */
    u64 blk_buf, blk_count, blk_done;       /* ... its user buffer, bytes left, bytes already done (or wait4 pid) */
    u64 wake_ns;                            /* BLK_SLEEP: monotonic time to wake at */
    struct sigaction actions[NSIG];         /* signal dispositions */
    u64 sigmask;                            /* blocked signals */
    u64 pending;                            /* pending signals */
    int in_sighandler;                      /* currently executing a signal handler */
    /* credentials for permission checks */
    u32 uid, gid, euid, egid;
    u32 suid, sgid;                         /* saved set-user-ID and set-group-ID */
};
struct pipe { int used, readers, writers; u32 head, len; u8 buf[PIPEBUF]; };
struct zombie { int used, parent, pid, status; };      /* a child that exited before its parent waited */
static struct pipe pipes[MAXPIPE];
static struct zombie zombies[16];
static long pm_id = -1;                     /* process manager, looked up on first execve */
static void pipe_end_closed(int pi, int writer);
static void pipe_wake(int pi);
static void proc_init_signal(u64 tid);
static long do_rt_sigaction(u64 tid, struct proc *p, long sig, u64 act, u64 oact, u64 sigsetsize);
static long do_rt_sigprocmask(u64 tid, struct proc *p, long how, u64 set, u64 oset, u64 sigsetsize);
static long do_rt_sigreturn(u64 tid, struct proc *p);
static void deliver_signal(u64 tid);
static void queue_signal(u64 tid, int sig);
static long do_setpgid(u64 tid, struct proc *p, long pid, long pgid);
static long do_getpgrp(u64 tid);
static long do_setsid(u64 tid, struct proc *p);
static long do_getsid(u64 tid, long pid);
static long do_tcsetpgrp(u64 tid, struct proc *p, long fd, long pgid);
static long do_ioctl(u64 tid, struct proc *p, long fd, long request, u64 arg);
static struct ofile ofiles[MAXOF];
static struct proc procs[16];
static u64 console, vfs, ramfs;
static u64 boot_sec;                        /* wall clock at start: used for files and directories without a time */
static char *iobuf;                         /* 8 pages: file data on its way to a client */
static char *namebuf;                       /* 1 page: directory entry names from the VFS */
static int of_in, of_out;                   /* shared console descriptions */
static int foreground_pgrp = 1;             /* foreground process group for terminal signals (starts as init's pgrp) */

static u64 page_up(u64 v) { return (v + 4095) & ~4095ULL; }
static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int has_prefix(const char *s, const char *prefix, u64 plen) {
    for (u64 i = 0; i < plen; i++) if (s[i] != prefix[i]) return 0;
    return 1;
}
static void zero(void *p, u64 n) { u8 *q = p; while (n--) *q++ = 0; }
static u64 fnv(const char *s) {            /* a stable inode number from the path (32 bits) */
    u64 h = 1469598103934665603ULL;
    while (*s) { h ^= (u8)*s++; h *= 1099511628211ULL; }
    return (h ^ (h >> 32)) & 0x7FFFFFFFULL;
}

/* choose filesystem by path prefix:
 *  1 = ramfs (writable): /tmp, /var, /home, /root
 *  0 = initrd vfs (read-only): everything else (/bin, /etc, /lib, /usr, /sbin, /dev, ...) */
static int fs_for_path(const char *path) {
    if (streq(path, "/tmp") || has_prefix(path, "/tmp/", 5)) return 1;
    if (streq(path, "/var") || has_prefix(path, "/var/", 5)) return 1;
    if (streq(path, "/home") || has_prefix(path, "/home/", 6)) return 1;
    if (streq(path, "/root") || has_prefix(path, "/root/", 6)) return 1;
    return 0;
}
static void put32(u8 *b, u64 off, u32 v) { for (int i = 0; i < 4; i++) b[off + i] = (u8)(v >> (8 * i)); }
static void put64(u8 *b, u64 off, u64 v) { for (int i = 0; i < 8; i++) b[off + i] = (u8)(v >> (8 * i)); }

/* ---- talking to the client's memory ----------------------------------------------------- */
static long copy_in(u64 tid, void *dst, u64 uva, u64 n) { return lx_copy(tid, uva, (u64)dst, n, 0) < 0 ? -EFAULT : 0; }
static long copy_out(u64 tid, u64 uva, const void *src, u64 n) { return lx_copy(tid, uva, (u64)src, n, 1) < 0 ? -EFAULT : 0; }

static long copy_path(u64 tid, u64 uva, char *out) {         /* a NUL-terminated string, page by page */
    u64 n = 0;
    for (;;) {
        u64 chunk = 4096 - ((uva + n) & 4095);
        if (chunk > 64) chunk = 64;
        if (n + chunk > PATHMAX) chunk = PATHMAX - n;
        if (!chunk) return -ENAMETOOLONG;
        if (lx_copy(tid, uva + n, (u64)(out + n), chunk, 0) < 0) return -EFAULT;
        for (u64 i = 0; i < chunk; i++) if (!out[n + i]) return 0;
        n += chunk;
    }
}

/* ---- console output: hand the console a fresh page (zero-copy) -------------------------- */
static void emit(const char *s, u64 n) {
    long r = sys_mmap(0, 1, PROT_WRITE);
    if (r == -1 || n > 4096) return;
    char *p = (char *)r;
    mem_copy(p, s, n);
    sys_send_pages(console, MSG_PRINT_PAGE, n, 0, (u64)p, 1, 0);
    sys_munmap((u64)p, 1);
}

static long console_write(u64 tid, u64 buf, u64 count) {
    u64 done = 0;
    while (done < count) {
        u64 chunk = count - done > 4096 ? 4096 : count - done;
        long r = sys_mmap(0, 1, PROT_WRITE);
        if (r == -1) return done ? (long)done : -ENOMEM;
        if (lx_copy(tid, buf + done, (u64)r, chunk, 0) < 0) {            /* client memory -> our page */
            sys_munmap((u64)r, 1);
            return done ? (long)done : -EFAULT;
        }
        sys_send_pages(console, MSG_PRINT_PAGE, chunk, 0, (u64)r, 1, 0); /* our page -> console, no copy */
        sys_munmap((u64)r, 1);
        done += chunk;
    }
    return (long)count;
}

/* ---- open files and descriptors ---------------------------------------------------------- */
static int ofile_alloc(void) {
    for (int i = 0; i < MAXOF; i++) if (!ofiles[i].refs) { zero(&ofiles[i], sizeof ofiles[i]); return i; }
    return -1;
}
static void ofile_put(int i) {
    struct ofile *o = &ofiles[i];
    if (--o->refs > 0) return;
    if ((o->kind == OF_FILE || o->kind == OF_DIR) && o->vh >= 0) vfs_close(vfs, (u64)o->vh);
    int pipe_kind = o->kind;
    long pipe_idx = o->vh;
    o->kind = OF_NONE;
    o->refs = 0;
    if (pipe_kind == OF_PIPE_R || pipe_kind == OF_PIPE_W) pipe_end_closed((int)pipe_idx, pipe_kind == OF_PIPE_W);
}
static struct ofile *fd_get(struct proc *p, long fd) {
    if (fd < 0 || fd >= MAXFD || p->fd[fd] < 0) return 0;
    return &ofiles[p->fd[fd]];
}
static int fd_alloc(struct proc *p, int min) {
    for (int i = min; i < MAXFD; i++) if (p->fd[i] < 0) return i;
    return -1;
}

static void proc_init_signal(u64 tid) {
    struct proc *p = &procs[tid];
    for (int i = 1; i < NSIG; i++) {
        p->actions[i].sa_handler = SIG_DFL;
        p->actions[i].sa_mask = 0;
        p->actions[i].sa_flags = 0;
        p->actions[i].sa_restorer = 0;
    }
    /* SIGKILL and SIGSTOP cannot be caught or ignored */
    p->actions[SIGKILL].sa_handler = SIG_DFL;
    p->actions[SIGSTOP].sa_handler = SIG_DFL;
    p->sigmask = 0;
    p->pending = 0;
    p->in_sighandler = 0;
}

static void proc_init(u64 tid, u64 image_end) {          /* a Linux task started by procmgr */
    struct proc *p = &procs[tid];
    zero(p, sizeof *p);
    p->used = 1;
    p->parent = -1;
    p->pgrp = (int)tid + 1;   /* each process starts in its own process group */
    p->session = (int)tid + 1; /* each process starts in its own session */
    p->tty_pgrp = 0;           /* no controlling tty yet */
    p->stopped = 0;            /* not stopped */
    p->brk_start = p->brk_mapped_end = p->brk_cur = image_end;
    p->mmap_next = UVIRT_MMAP_BASE;
    for (int i = 0; i < MAXFD; i++) p->fd[i] = -1;
    p->cwd[0] = '/';
    p->fd[0] = of_in; p->fd[1] = of_out; p->fd[2] = of_out;
    ofiles[of_in].refs++; ofiles[of_out].refs += 2;
    /* credentials: all start as root (uid 0) for now */
    p->uid = p->gid = p->euid = p->egid = p->suid = p->sgid = 0;
    proc_init_signal(tid);
}

static void proc_clone(u64 parent, u64 child) {          /* fork: the child starts as a copy */
    mem_copy(&procs[child], &procs[parent], sizeof(struct proc));
    struct proc *c = &procs[child];
    c->used = 1;
    c->parent = (int)parent;
    c->exited = 0;
    c->blk = BLK_NONE;
    c->pending = 0;           /* child doesn't inherit parent's pending signals */
    c->in_sighandler = 0;
    for (int i = 0; i < MAXFD; i++) if (c->fd[i] >= 0) ofiles[c->fd[i]].refs++;
    /* credentials are inherited (copied via mem_copy) */
}

static void proc_exit(u64 tid) {
    struct proc *p = &procs[tid];
    if (!p->used) return;
    int status = p->exited ? p->exit_status : 11;          /* a fault looks like SIGSEGV */
    int parent = p->parent;
    p->blk = BLK_NONE;
    for (int i = 0; i < MAXFD; i++) if (p->fd[i] >= 0) { ofile_put(p->fd[i]); p->fd[i] = -1; }
    p->used = 0;
    for (int q = 0; q < 16; q++) if (procs[q].used && procs[q].parent == (int)tid) procs[q].parent = -1;
    for (int z = 0; z < 16; z++) if (zombies[z].used && zombies[z].parent == (int)tid) zombies[z].used = 0;
    if (parent < 0 || !procs[parent].used) return;
    struct proc *pp = &procs[parent];
    if (pp->blk == BLK_WAIT && (pp->blk_count == (u64)-1 || pp->blk_count == tid + 1)) {   /* parent is waiting */
        long ret = (long)(tid + 1);
        pp->blk = BLK_NONE;
        if (pp->blk_buf) {
            int st = status;
            if (copy_out((u64)parent, pp->blk_buf, &st, 4) < 0) ret = -EFAULT;
        }
        lx_reply((u64)parent, ret);
        /* Deliver any pending signals to the woken parent */
        deliver_signal((u64)parent);
        return;
    }
    for (int z = 0; z < 16; z++)                            /* nobody waiting yet: remember the exit */
        if (!zombies[z].used) { zombies[z].used = 1; zombies[z].parent = parent; zombies[z].pid = (int)tid + 1; zombies[z].status = status; return; }
}

/* ---- signal handling ---------------------------------------------------------------------------- */
static void queue_signal(u64 tid, int sig) {
    if (sig < 1 || sig >= NSIG) return;
    struct proc *p = &procs[tid];
    if (!p->used) return;
    u64 mask = 1ULL << (sig - 1);
    if (p->pending & mask) return;   /* already pending */
    p->pending |= mask;
    /* If the process is blocked in a syscall that can be interrupted, wake it up */
    if (p->blk == BLK_PIPE_READ || p->blk == BLK_PIPE_WRITE || p->blk == BLK_WAIT || p->blk == BLK_SLEEP) {
        /* The signal will be delivered when the process is next scheduled */
    }
}

/* Terminate a target process immediately, even if it is spinning in user
 * mode and will never re-enter a syscall where deliver_signal() could run.
 * Mirrors deliver_signal()'s default terminate action: exit status = sig & 0x7F.
 * The caller must ensure t != the calling tid (self-kill keeps its NOREPLY path). */
static void kill_now(u64 t, int sig) {
    struct proc *p = &procs[t];
    if (!p->used) return;
    p->exited = 1;
    p->exit_status = (sig & 0x7F);
    lx_kill(t);
}

static void send_signal_to_pgrp(int pgrp, int sig) {
    if (sig < 1 || sig >= NSIG) return;
    for (u64 t = 0; t < 16; t++) {
        struct proc *p = &procs[t];
        if (p->used && p->pgrp == pgrp) {
            queue_signal(t, sig);
        }
    }
}

/* Continue a stopped process */
static void continue_process(u64 tid) {
    struct proc *p = &procs[tid];
    if (!p->used || !p->stopped) return;
    p->stopped = 0;
    /* If the process was waiting, it will be rescheduled */
}

static void stop_process(u64 tid, int sig) {
    struct proc *p = &procs[tid];
    if (!p->used || p->stopped) return;
    p->stopped = 1;
    p->exit_status = (sig & 0x7F) | 0x80;  /* encode stop signal in status */
    /* Notify parent via SIGCHLD */
    if (p->parent >= 0 && p->parent < 16 && procs[p->parent].used) {
        queue_signal((u64)p->parent, SIGCHLD);
    }
    /* The process will not be scheduled again until SIGCONT */
}

static void deliver_signal(u64 tid) {
    struct proc *p = &procs[tid];
    if (!p->used || p->in_sighandler) return;

    u64 pending = p->pending & ~p->sigmask;
    if (!pending) return;

    /* Find the lowest-numbered pending signal */
    int sig = 0;
    for (int i = 1; i < NSIG; i++) {
        if (pending & (1ULL << (i - 1))) {
            sig = i;
            break;
        }
    }
    if (!sig) return;

    /* Clear the pending signal */
    p->pending &= ~(1ULL << (sig - 1));

    struct sigaction *act = &p->actions[sig];

    /* Default action: SIG_DFL */
    if (act->sa_handler == SIG_DFL) {
        switch (sig) {
        case SIGCHLD:
        case SIGURG:
        case SIGWINCH:
            return;  /* ignored by default */
        case SIGCONT:
            /* Continue if stopped */
            continue_process(tid);
            return;
        case SIGSTOP:
        case SIGTSTP:
        case SIGTTIN:
        case SIGTTOU:
            /* Stop the process */
            stop_process(tid, sig);
            return;
        default:
            /* terminate */
            p->exited = 1;
            p->exit_status = (sig & 0x7F);
            lx_kill(tid);
            return;
        }
    }

    /* Ignored */
    if (act->sa_handler == SIG_IGN) {
        return;
    }

    /* Custom handler - set up signal frame */
    p->in_sighandler = 1;

    /* Get current registers */
    struct lx_regs regs;
    if (lx_getregs(tid, &regs) < 0) {
        p->in_sighandler = 0;
        return;
    }

    /* Align stack to 16 bytes and allocate signal frame */
    u64 frame_size = sizeof(struct sigframe);
    u64 rsp = (regs.rsp - frame_size) & ~0xFULL;

    struct sigframe frame;
    zero(&frame, sizeof(frame));
    frame.rdi = regs.a0;
    frame.rsi = regs.a1;
    frame.rdx = regs.a2;
    frame.rcx = regs.a3;
    frame.r8 = regs.a4;
    frame.r9 = regs.a5;
    frame.rax = regs.nr;
    frame.rbx = regs.a0;  /* approximation */
    frame.rbp = regs.a0;  /* approximation */
    frame.r10 = 0;
    frame.r11 = 0;
    frame.r12 = 0;
    frame.r13 = 0;
    frame.r14 = 0;
    frame.r15 = 0;
    frame.rip = regs.rip;
    frame.rsp = regs.rsp;
    frame.rflags = regs.rflags;
    frame.sig = sig;
    frame.sigmask = p->sigmask;
    frame.handler = act->sa_handler;
    frame.restorer = act->sa_restorer;

    /* Copy signal frame to user stack */
    if (copy_out(tid, rsp, &frame, sizeof(frame)) < 0) {
        p->in_sighandler = 0;
        return;
    }

    /* Update signal mask if SA_NODEFER not set */
    if (!(act->sa_flags & SA_NODEFER)) {
        p->sigmask |= act->sa_mask;
        p->sigmask |= (1ULL << (sig - 1));  /* block the signal being handled */
    }

    /* Set up registers for handler execution */
    regs.rip = act->sa_handler;
    regs.rsp = rsp;
    regs.a0 = sig;  /* first argument: signal number */
    regs.a1 = 0;    /* siginfo_t* - not implemented yet */
    regs.a2 = rsp;  /* ucontext_t* - pointer to signal frame */

    if (lx_setregs(tid, &regs) < 0) {
        p->in_sighandler = 0;
        return;
    }
}

/* rt_sigaction: examine and change a signal action */
static long do_rt_sigaction(u64 tid, struct proc *p, long sig, u64 act, u64 oact, u64 sigsetsize) {
    (void)sigsetsize;
    if (sig <= 0 || sig >= NSIG) return -EINVAL;
    if (sig == SIGKILL || sig == SIGSTOP) return -EINVAL;

    if (oact) {
        struct sigaction old = p->actions[sig];
        if (copy_out(tid, oact, &old, sizeof(old)) < 0) return -EFAULT;
    }
    if (act) {
        struct sigaction newact;
        if (copy_in(tid, &newact, act, sizeof(newact)) < 0) return -EFAULT;
        p->actions[sig] = newact;
    }
    return 0;
}

/* rt_sigprocmask: examine and change blocked signals */
static long do_rt_sigprocmask(u64 tid, struct proc *p, long how, u64 set, u64 oset, u64 sigsetsize) {
    (void)sigsetsize;
    if (oset) {
        if (copy_out(tid, oset, &p->sigmask, 8) < 0) return -EFAULT;
    }
    if (set) {
        u64 newmask;
        if (copy_in(tid, &newmask, set, 8) < 0) return -EFAULT;
        switch (how) {
        case SIG_BLOCK:
            p->sigmask |= newmask;
            break;
        case SIG_UNBLOCK:
            p->sigmask &= ~newmask;
            break;
        case SIG_SETMASK:
            p->sigmask = newmask;
            break;
        default:
            return -EINVAL;
        }
        /* SIGKILL and SIGSTOP cannot be blocked */
        p->sigmask &= ~((1ULL << (SIGKILL - 1)) | (1ULL << (SIGSTOP - 1)));
    }
    return 0;
}

/* rt_sigreturn: return from signal handler */
static long do_rt_sigreturn(u64 tid, struct proc *p) {
    struct lx_regs regs;
    if (lx_getregs(tid, &regs) < 0) return -EFAULT;

    /* The signal frame is at the current rsp */
    u64 frame_va = regs.rsp;
    struct sigframe frame;
    if (copy_in(tid, &frame, frame_va, sizeof(frame)) < 0) return -EFAULT;

    /* Restore signal mask */
    p->sigmask = frame.sigmask;
    p->in_sighandler = 0;

    /* Restore registers */
    regs.rip = frame.rip;
    regs.rsp = frame.rsp;
    regs.rflags = frame.rflags;
    regs.nr = frame.rax;
    regs.a0 = frame.rdi;
    regs.a1 = frame.rsi;
    regs.a2 = frame.rdx;
    regs.a3 = frame.rcx;
    regs.a4 = frame.r8;
    regs.a5 = frame.r9;

    if (lx_setregs(tid, &regs) < 0) return -EFAULT;

    return 0;
}

/* ---- pipes ------------------------------------------------------------------------------------- */
static long pipe_try_read(u64 tid, int pi, u64 ubuf, u64 count) {   /* n > 0, 0 at end, -EAGAIN if it must wait */
    struct pipe *pp = &pipes[pi];
    if (!count) return 0;
    if (!pp->len) return pp->writers ? -EAGAIN : 0;
    static u8 tmp[PIPEBUF];
    u64 n = count < pp->len ? count : pp->len;
    for (u64 i = 0; i < n; i++) tmp[i] = pp->buf[(pp->head + i) % PIPEBUF];
    if (copy_out(tid, ubuf, tmp, n) < 0) return -EFAULT;
    pp->head = (pp->head + (u32)n) % PIPEBUF;
    pp->len -= (u32)n;
    return (long)n;
}

static long pipe_try_write(u64 tid, int pi, u64 ubuf, u64 count) {  /* n > 0, -EAGAIN if full, -EPIPE if no reader */
    struct pipe *pp = &pipes[pi];
    if (!pp->readers) return -EPIPE;
    if (!count) return 0;
    u64 space = PIPEBUF - pp->len;
    if (!space) return -EAGAIN;
    static u8 tmp[PIPEBUF];
    u64 n = count < space ? count : space;
    if (copy_in(tid, tmp, ubuf, n) < 0) return -EFAULT;
    for (u64 i = 0; i < n; i++) pp->buf[(pp->head + pp->len + i) % PIPEBUF] = tmp[i];
    pp->len += (u32)n;
    return (long)n;
}

/* something changed on pipe `pi`: let parked readers and writers make progress */
static void pipe_wake(int pi) {
    int progress;
    do {
        progress = 0;
        for (u64 t = 0; t < 16; t++) {
            struct proc *p = &procs[t];
            if (!p->used || (p->blk != BLK_PIPE_READ && p->blk != BLK_PIPE_WRITE)) continue;
            if (ofiles[p->blk_of].vh != pi) continue;
            if (p->blk == BLK_PIPE_READ) {
                long r = pipe_try_read(t, pi, p->blk_buf, p->blk_count);
                if (r == -EAGAIN) continue;
                p->blk = BLK_NONE;
                lx_reply(t, r);
                progress = 1;
            } else {
                long r = pipe_try_write(t, pi, p->blk_buf, p->blk_count);
                if (r == -EAGAIN) continue;
                progress = 1;
                if (r < 0) { p->blk = BLK_NONE; lx_reply(t, p->blk_done ? (long)p->blk_done : r); continue; }
                p->blk_buf += (u64)r; p->blk_count -= (u64)r; p->blk_done += (u64)r;
                if (p->blk_count == 0) { p->blk = BLK_NONE; lx_reply(t, (long)p->blk_done); }
            }
        }
    } while (progress);
    /* Deliver signals to any processes that were woken up */
    for (u64 t = 0; t < 16; t++) {
        struct proc *p = &procs[t];
        if (p->used && (p->blk == BLK_NONE || p->blk == BLK_PIPE_READ || p->blk == BLK_PIPE_WRITE)) {
            deliver_signal(t);
        }
    }
}

static void pipe_end_closed(int pi, int writer) {
    struct pipe *pp = &pipes[pi];
    if (writer) pp->writers--; else pp->readers--;
    pipe_wake(pi);
    if (!pp->readers && !pp->writers) pp->used = 0;
}

/* ---- paths ------------------------------------------------------------------------------------ */
static long normalize(const char *base, const char *path, char *out) {   /* -> absolute, no . or .. */
    u64 o;
    if (path[0] == '/') { out[0] = '/'; o = 1; }
    else { o = slen(base); mem_copy(out, base, o); }
    for (const char *p = path; *p; ) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/') p++;
        u64 clen = (u64)(p - s);
        if (clen == 1 && s[0] == '.') continue;
        if (clen == 2 && s[0] == '.' && s[1] == '.') {
            while (o > 1 && out[o - 1] != '/') o--;
            if (o > 1) o--;
            continue;
        }
        if (o + 1 + clen >= PATHMAX) return -ENAMETOOLONG;
        if (o != 1) out[o++] = '/';
        mem_copy(out + o, s, clen);
        o += clen;
    }
    out[o] = 0;
    return 0;
}

/* path argument (dirfd-relative like openat) -> absolute path */
static long resolve(struct proc *p, u64 tid, long dirfd, u64 upath, char *abs) {
    char path[PATHMAX];
    long e = copy_path(tid, upath, path);
    if (e < 0) return e;
    if (!path[0]) return -ENOENT;
    const char *base = p->cwd;
    if (path[0] != '/' && dirfd != AT_FDCWD) {
        struct ofile *d = fd_get(p, dirfd);
        if (!d) return -EBADF;
        if (d->kind != OF_DIR) return -ENOTDIR;
        base = d->path;
    }
    return normalize(base, path, abs);
}

struct node { int type; u64 size, ino, mtime; u32 mode; int dev; int fs; };    /* fs: 0=vfs, 1=ramfs; dev: 0 none, 1 null, 2 zero, 3 tty */

static long lookup(const char *abs, struct node *n) {
    zero(n, sizeof *n);
    n->ino = fnv(abs);
    n->mtime = boot_sec;
    if (streq(abs, "/dev/null") || streq(abs, "/dev/zero") || streq(abs, "/dev/tty")) {
        n->type = N_CHR; n->mode = 0666;
        n->dev = abs[5] == 'n' ? 1 : abs[5] == 'z' ? 2 : 3;
        n->fs = 0;
        return 0;
    }
    int use_ramfs = fs_for_path(abs);
    n->fs = use_ramfs;                       /* set even when vfs_stat fails (ENOENT) */
    u64 tm = 0;
    long r = use_ramfs ? vfs_stat(ramfs, abs, &tm) : vfs_stat(vfs, abs, &tm);
    if (r < 0) return r;                                          /* VFS error numbers match Linux's */
    n->type = (int)(tm & 0xFF);
    n->mode = (u32)(tm >> 8) & 07777;
    if ((tm >> 24) & 0xFFFFFFFFULL) n->mtime = (tm >> 24) & 0xFFFFFFFFULL;     /* files carry their own time */
    n->size = (u64)r;
    return 0;
}

/* ---- opening, reading, seeking --------------------------------------------------------------- */
static long do_openat(struct proc *p, u64 tid, long dirfd, u64 upath, u64 flags) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    long le = lookup(abs, &n);
    int write_intent = (flags & 3) || (flags & (0x40 | 0x200));   /* write access / O_CREAT / O_TRUNC */
    if (write_intent && !(le == 0 && n.type == N_CHR)) {
        if (n.fs == 0) return (le < 0 && !(flags & 0x40)) ? le : -EROFS;
        /* ramfs: allow creation if path doesn't exist */
    }
    if (le < 0) {
        if (flags & 0x40) {   /* O_CREAT */
            /* create the file in ramfs */
            long h = vfs_create(ramfs, abs, 0644);
            if (h < 0) return h == VFS_ENOMEM ? -ENFILE : h;
            n.type = N_FILE; n.mode = 0644; n.size = 0; n.mtime = boot_sec; n.fs = 1;
            le = 0;
        } else {
            return le;
        }
    }
    if ((flags & 0x10000) && n.type != N_DIR) return -ENOTDIR;   /* O_DIRECTORY */
    if (write_intent && (flags & 0x200)) {  /* O_TRUNC */
        long r = vfs_truncate(n.fs ? ramfs : vfs, abs, 0);
        if (r < 0) return r;
        n.size = 0;
    }
    int fd = fd_alloc(p, 0);
    if (fd < 0) return -EMFILE;
    int oi = ofile_alloc();
    if (oi < 0) return -ENFILE;
    struct ofile *o = &ofiles[oi];
    o->vh = -1;
    o->size = n.size; o->mode = n.mode; o->ino = n.ino; o->mtime = n.mtime; o->fs = n.fs;
    mem_copy(o->path, abs, slen(abs) + 1);
    if (n.type == N_CHR) {
        o->kind = n.dev == 1 ? OF_NULL : n.dev == 2 ? OF_ZERO : OF_CONOUT;
    } else {
        u64 sz;
        long h = (n.fs ? vfs_open(ramfs, abs, &sz) : vfs_open(vfs, abs, &sz));
        if (h < 0) return h == VFS_ENOMEM ? -ENFILE : h;
        o->vh = h;
        o->kind = n.type == N_DIR ? OF_DIR : OF_FILE;
    }
    o->refs = 1;
    p->fd[fd] = oi;
    p->cloexec[fd] = (flags & 0x80000) != 0;                  /* O_CLOEXEC */
    return fd;
}

/* one line from the keyboard via the console server: its length, 0 at end of input (Ctrl-D) */
static long console_line(char *out) {
    struct msg m;
    sys_send(console, CON_LINEWAIT, 0, 0);
    sys_recv_from(&m, console);
    if ((long)m.a < 0) return 0;
    sys_send_pages(console, CON_LINEGET, 0, 0, (u64)iobuf, 1, 1);
    sys_recv_from(&m, console);
    long len = (long)m.a;
    if (len <= 0 || len > LINEMAX) return 0;
    mem_copy(out, iobuf, (u64)len);
    return len;
}

static long stdin_read(u64 tid, struct proc *p, u64 ubuf, u64 count) {
    if (p->in_pos >= p->in_len) {                            /* nothing buffered: wait for a line */
        long n = console_line(p->inbuf);
        if (n <= 0) return 0;                                /* end of input */
        p->in_len = (int)n; p->in_pos = 0;
    }
    u64 n = (u64)(p->in_len - p->in_pos);
    if (n > count) n = count;
    if (copy_out(tid, ubuf, p->inbuf + p->in_pos, n) < 0) return -EFAULT;
    p->in_pos += (int)n;
    return (long)n;
}

static long do_read(u64 tid, struct proc *p, long fd, u64 ubuf, u64 count, int positional, u64 poff) {
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    switch (o->kind) {
    case OF_CONIN: return positional ? -ESPIPE : stdin_read(tid, p, ubuf, count);
    case OF_PIPE_R: {
        if (positional) return -ESPIPE;
        long r = pipe_try_read(tid, (int)o->vh, ubuf, count);
        if (r == -EAGAIN) {                                      /* empty: park the reader until data or EOF */
            p->blk = BLK_PIPE_READ; p->blk_of = p->fd[fd]; p->blk_buf = ubuf; p->blk_count = count;
            return NOREPLY;
        }
        if (r > 0) pipe_wake((int)o->vh);                        /* room for a parked writer */
        return r;
    }
    case OF_NULL: return 0;
    case OF_ZERO: {
        if (count > 4096) count = 4096;
        static const char z[4096];
        return copy_out(tid, ubuf, z, count) < 0 ? -EFAULT : (long)count;
    }
    case OF_DIR: return -EISDIR;
    case OF_FILE: break;
    default: return -EBADF;
    }
    u64 pos = positional ? poff : o->off;
    if (pos >= o->size || !count) return 0;
    u64 n = count;
    if (n > 8 * 4096) n = 8 * 4096;
    if (n > o->size - pos) n = o->size - pos;
    long r = vfs_read(o->fs ? ramfs : vfs, (u64)o->vh, pos, iobuf, n);
    if (r < 0) return r;
    if (r && copy_out(tid, ubuf, iobuf, (u64)r) < 0) return -EFAULT;
    if (!positional) o->off += (u64)r;
    return r;
}

static long do_write(u64 tid, struct proc *p, long fd, u64 buf, u64 count) {
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    if (o->kind == OF_CONOUT) return console_write(tid, buf, count);
    if (o->kind == OF_PIPE_W) {
        long r = pipe_try_write(tid, (int)o->vh, buf, count);
        if (r == -EPIPE) {
            queue_signal(tid, SIGPIPE);  /* send SIGPIPE when writing to a pipe with no readers */
            return -EPIPE;
        }
        if (r < 0 && r != -EAGAIN) return r;
        u64 done = r > 0 ? (u64)r : 0;
        if (r > 0) pipe_wake((int)o->vh);                        /* a parked reader can go */
        if (done < count) {                                      /* full: park the writer for the rest */
            p->blk = BLK_PIPE_WRITE; p->blk_of = p->fd[fd]; p->blk_buf = buf + done;
            p->blk_count = count - done; p->blk_done = done;
            return NOREPLY;
        }
        return (long)done;
    }
    if (o->kind == OF_NULL || o->kind == OF_ZERO) return (long)count;
    if (o->kind != OF_FILE) return -EBADF;
    /* write to file - only supported on ramfs */
    if (o->fs == 0) return -EROFS;
    u64 pos = o->off;
    u64 n = count;
    if (n > 8 * 4096) n = 8 * 4096;
    if (n && copy_in(tid, iobuf, buf, n) < 0) return -EFAULT;
    long r = vfs_write(ramfs, (u64)o->vh, pos, iobuf, n);
    if (r < 0) return r;
    o->off += (u64)r;
    if ((u64)o->off > o->size) o->size = o->off;
    return r;
}

static long do_writev(u64 tid, struct proc *p, long fd, u64 iov_va, u64 cnt) {
    struct { u64 base, len; } iov[16];
    long total = 0;
    if (cnt > 1024) return -EINVAL;
    struct ofile *po = fd_get(p, fd);
    if (po && po->kind == OF_PIPE_W) {                         /* pipes: write what fits; short writes are legal */
        u64 n = cnt > 16 ? 16 : cnt;
        if (copy_in(tid, iov, iov_va, n * 16) < 0) return -EFAULT;
        for (u64 j = 0; j < n; j++) {
            long w = pipe_try_write(tid, (int)po->vh, iov[j].base, iov[j].len);
            if (w == -EPIPE) {
                queue_signal(tid, SIGPIPE);
                return total ? total : -EPIPE;
            }
            if (w == -EAGAIN) break;
            if (w < 0) return total ? total : w;
            total += w;
            if ((u64)w < iov[j].len) break;
        }
        if (total == 0 && iov[0].len) return do_write(tid, p, fd, iov[0].base, iov[0].len);   /* may park */
        pipe_wake((int)po->vh);
        return total;
    }
    for (u64 i = 0; i < cnt; ) {
        u64 n = cnt - i > 16 ? 16 : cnt - i;
        if (copy_in(tid, iov, iov_va + i * 16, n * 16) < 0) return total ? total : -EFAULT;
        for (u64 j = 0; j < n; j++) {
            long w = do_write(tid, p, fd, iov[j].base, iov[j].len);
            if (w < 0) return total ? total : w;
            total += w;
        }
        i += n;
    }
    return total;
}

static long do_lseek(struct proc *p, long fd, long off, long whence) {
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    if (o->kind == OF_DIR) {
        if (whence == 0 && off == 0) { o->dir_idx = 0; return 0; }
        return -EINVAL;
    }
    if (o->kind != OF_FILE) return -ESPIPE;
    long base = whence == 0 ? 0 : whence == 1 ? (long)o->off : whence == 2 ? (long)o->size : -1;
    if (base < 0 || base + off < 0) return -EINVAL;
    o->off = (u64)(base + off);
    return base + off;
}

static long do_close(struct proc *p, long fd) {
    if (fd < 0 || fd >= MAXFD || p->fd[fd] < 0) return -EBADF;
    ofile_put(p->fd[fd]);
    p->fd[fd] = -1;
    p->cloexec[fd] = 0;
    return 0;
}

static long do_dup(struct proc *p, long oldfd, long newfd, int min, int cloexec) {   /* newfd < 0: lowest free >= min */
    if (!fd_get(p, oldfd)) return -EBADF;
    if (newfd < 0) { newfd = fd_alloc(p, min); if (newfd < 0) return -EMFILE; }
    else if (newfd >= MAXFD) return -EBADF;
    if (newfd == oldfd) return newfd;
    if (p->fd[newfd] >= 0) do_close(p, newfd);
    p->fd[newfd] = p->fd[oldfd];
    p->cloexec[newfd] = (u8)cloexec;
    ofiles[p->fd[oldfd]].refs++;
    return newfd;
}

static long do_fcntl(struct proc *p, long fd, long cmd, long arg) {
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    switch (cmd) {
    case 0:    return do_dup(p, fd, -1, (int)arg, 0);                /* F_DUPFD */
    case 1030: return do_dup(p, fd, -1, (int)arg, 1);                /* F_DUPFD_CLOEXEC */
    case 1:    return p->cloexec[fd];                                /* F_GETFD */
    case 2:    p->cloexec[fd] = (u8)(arg & 1); return 0;             /* F_SETFD */
    case 4:    return 0;                                             /* F_SETFL */
    case 3:    return o->kind == OF_CONOUT || o->kind == OF_PIPE_W ? 1 : 0;   /* F_GETFL: O_WRONLY / O_RDONLY */
    }
    return -EINVAL;
}

/* ---- directory listing (Linux dirent64) ---------------------------------------------------- */
static long do_getdents(u64 tid, struct proc *p, long fd, u64 ubuf, u64 count) {
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    if (o->kind != OF_DIR) return -ENOTDIR;
    static u8 dbuf[4096];
    if (count > sizeof dbuf) count = sizeof dbuf;
    u64 used = 0;
    for (;;) {
        char name[256];
        int dtype;
        u64 idx = o->dir_idx;
        if (idx == 0)      { name[0] = '.'; name[1] = 0; dtype = 4; }
        else if (idx == 1) { name[0] = name[1] = '.'; name[2] = 0; dtype = 4; }
        else {
            u64 t = 0;
            if (vfs_readdir(o->fs ? ramfs : vfs, (u64)o->vh, idx - 2, namebuf, &t) != 0) break;   /* end of directory */
            u64 i = 0;
            while (i < 255 && namebuf[i]) { name[i] = namebuf[i]; i++; }
            name[i] = 0;
            dtype = t == VFS_DIR ? 4 : 8;
        }
        u64 nl = slen(name);
        u64 reclen = (19 + nl + 1 + 7) & ~7ULL;
        if (used + reclen > count) { if (!used) return -EINVAL; break; }
        zero(dbuf + used, reclen);
        put64(dbuf, used, idx + 1000);                                 /* d_ino */
        put64(dbuf, used + 8, idx + 1);                                /* d_off */
        dbuf[used + 16] = (u8)reclen; dbuf[used + 17] = (u8)(reclen >> 8);
        dbuf[used + 18] = (u8)dtype;
        mem_copy(dbuf + used + 19, name, nl + 1);
        used += reclen;
        o->dir_idx++;
    }
    if (used && copy_out(tid, ubuf, dbuf, used) < 0) return -EFAULT;
    return (long)used;
}

/* ---- file information ----------------------------------------------------------------------- */
static void fill_stat(u8 *b, int type, u64 size, u32 mode, u64 ino, u64 mtime) {
    zero(b, 144);
    if (type == N_DIR) size = 4096;            /* directories report one block, like most filesystems */
    u32 fmt = type == N_DIR ? 0040000 : type == N_CHR ? 0020000 : type == N_FIFO ? 0010000 : 0100000;
    put64(b, 8, ino);                          /* st_ino */
    put64(b, 16, type == N_DIR ? 2 : 1);       /* st_nlink */
    put32(b, 24, fmt | mode);                  /* st_mode */
    put64(b, 48, size);                        /* st_size */
    put64(b, 56, 4096);                        /* st_blksize */
    put64(b, 64, ((size + 4095) / 4096) * 8);  /* st_blocks: 512-byte units, allocated in 4 KiB blocks */
    put64(b, 72, mtime); put64(b, 88, mtime); put64(b, 104, mtime);   /* atime, mtime, ctime (seconds) */
}                                              /* uid and gid stay 0 */

static long stat_to_client(u64 tid, u64 ubuf, struct node *n) {
    u8 st[144];
    fill_stat(st, n->type, n->size, n->mode, n->ino, n->mtime);
    return copy_out(tid, ubuf, st, 144);
}

static long do_fstat(u64 tid, struct proc *p, long fd, u64 ubuf) {
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    struct node n;
    zero(&n, sizeof n);
    n.type = o->kind == OF_DIR ? N_DIR : o->kind == OF_FILE ? N_FILE :
             (o->kind == OF_PIPE_R || o->kind == OF_PIPE_W) ? N_FIFO : N_CHR;
    n.size = o->size; n.ino = o->ino ? o->ino : (u64)fd + 1; n.mtime = o->mtime ? o->mtime : boot_sec;
    n.mode = o->kind == OF_FILE || o->kind == OF_DIR ? o->mode : 0620;
    return stat_to_client(tid, ubuf, &n);
}

static long do_stat_path(u64 tid, struct proc *p, long dirfd, u64 upath, u64 ubuf) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    return e < 0 ? e : stat_to_client(tid, ubuf, &n);
}

static long do_newfstatat(u64 tid, struct proc *p, long dirfd, u64 upath, u64 ubuf, u64 flags) {
    if (flags & AT_EMPTY_PATH) {                                    /* fstatat(fd, "", buf, AT_EMPTY_PATH) */
        char c;
        if (copy_in(tid, &c, upath, 1) == 0 && c == 0) return do_fstat(tid, p, dirfd, ubuf);
    }
    return do_stat_path(tid, p, dirfd, upath, ubuf);
}

static long do_access(u64 tid, struct proc *p, long dirfd, u64 upath, u64 mode) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e < 0) return e;
    if ((mode & 2) && n.fs == 0) return -EROFS;                      /* W_OK on a read-only filesystem */
    if ((mode & 1) && !(n.mode & 0111)) return -13;                  /* X_OK: EACCES */
    return 0;
}

/* ---- file mutation operations (ramfs only) -------------------------------------------------- */
static long do_unlinkat(u64 tid, struct proc *p, long dirfd, u64 upath, u64 flags) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e < 0) return e;
    if (n.fs == 0) return -EROFS;
    if (n.type == N_DIR) {
        if (!(flags & 0x200)) return -EISDIR;                        /* not AT_REMOVEDIR */
        return vfs_rmdir(ramfs, abs);
    }
    return vfs_unlink(ramfs, abs);
}

static long do_renameat(u64 tid, struct proc *p, long olddirfd, u64 uoldpath, long newdirfd, u64 unewpath) {
    char oldabs[PATHMAX], newabs[PATHMAX];
    long e = resolve(p, tid, olddirfd, uoldpath, oldabs);
    if (e < 0) return e;
    e = resolve(p, tid, newdirfd, unewpath, newabs);
    if (e < 0) return e;
    struct node n;
    e = lookup(oldabs, &n);
    if (e < 0) return e;
    if (n.fs == 0) return -EROFS;
    return vfs_rename(ramfs, oldabs, newabs);
}

static long do_mkdirat(u64 tid, struct proc *p, long dirfd, u64 upath, u64 mode) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e == 0) return -EEXIST;
    if (fs_for_path(abs) == 0) return -EROFS;
    return vfs_mkdir(ramfs, abs, (u32)mode & 07777);
}

static long do_rmdir(u64 tid, struct proc *p, long dirfd, u64 upath) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e < 0) return e;
    if (n.fs == 0) return -EROFS;
    if (n.type != N_DIR) return -ENOTDIR;
    return vfs_rmdir(ramfs, abs);
}

static long do_ftruncate(u64 tid, struct proc *p, long fd, u64 length) {
    (void)tid;
    struct ofile *o = fd_get(p, fd);
    if (!o) return -EBADF;
    if (o->kind != OF_FILE) return -EINVAL;
    if (o->fs == 0) return -EROFS;
    long r = vfs_truncate(ramfs, o->path, length);
    if (r < 0) return r;
    o->size = length;
    if (o->off > o->size) o->off = o->size;
    return 0;
}

static long do_truncate_path(u64 tid, struct proc *p, long dirfd, u64 upath, u64 length) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e < 0) return e;
    if (n.fs == 0) return -EROFS;
    if (n.type != N_FILE) return -EISDIR;
    long r = vfs_truncate(ramfs, abs, length);
    if (r < 0) return r;
    return 0;
}

static long do_readlink(u64 tid, struct proc *p, long dirfd, u64 upath) {
    char abs[PATHMAX];
    long e = resolve(p, tid, dirfd, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    return e < 0 ? e : -EINVAL;                                      /* there are no symlinks: EINVAL */
}

static long do_getcwd(u64 tid, struct proc *p, u64 ubuf, u64 size) {
    u64 n = slen(p->cwd) + 1;
    if (n > size) return -ERANGE;
    return copy_out(tid, ubuf, p->cwd, n) < 0 ? -EFAULT : (long)n;
}

static long do_chdir(u64 tid, struct proc *p, u64 upath) {
    char abs[PATHMAX];
    long e = resolve(p, tid, AT_FDCWD, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e < 0) return e;
    if (n.type != N_DIR) return -ENOTDIR;
    mem_copy(p->cwd, abs, slen(abs) + 1);
    return 0;
}

static long do_statfs(u64 tid, u64 ubuf) {
    u8 b[120];
    zero(b, sizeof b);
    put64(b, 0, 0x858458f6);                   /* f_type: ramfs-like */
    put64(b, 8, 4096);                         /* f_bsize */
    put64(b, 16, 256); put64(b, 56 + 8, 255);  /* f_blocks (placeholder), f_namelen */
    put64(b, 72, 4096);                        /* f_frsize */
    put64(b, 80, 1);                           /* f_flags: ST_RDONLY */
    return copy_out(tid, ubuf, b, sizeof b) < 0 ? -EFAULT : 0;
}

/* ---- time -------------------------------------------------------------------------------------- */
static void arm_timer(void) {                         /* one kernel timer, set to the earliest sleeper */
    u64 best = 0;
    for (u64 t = 0; t < 16; t++)
        if (procs[t].used && procs[t].blk == BLK_SLEEP && (!best || procs[t].wake_ns < best)) best = procs[t].wake_ns;
    sys_timer_set(best);                              /* 0 cancels it */
}

static void timer_fired(void) {                       /* wake every sleeper whose time has come */
    u64 now = sys_clock(1);
    for (u64 t = 0; t < 16; t++) {
        struct proc *p = &procs[t];
        if (p->used && p->blk == BLK_SLEEP && p->wake_ns <= now) { p->blk = BLK_NONE; lx_reply(t, 0); }
    }
    /* Deliver signals to any processes that were woken up */
    for (u64 t = 0; t < 16; t++) {
        struct proc *p = &procs[t];
        if (p->used && p->blk == BLK_NONE) {
            deliver_signal(t);
        }
    }
    arm_timer();
}

static long do_nanosleep(u64 tid, struct proc *p, u64 ureq, int absolute, long clk) {
    u64 ts[2];
    if (copy_in(tid, ts, ureq, 16) < 0) return -EFAULT;
    if ((long)ts[0] < 0 || ts[1] >= 1000000000ULL) return -EINVAL;
    if (ts[0] > 315360000ULL) ts[0] = 315360000ULL;      /* cap at ten years: no overflow */
    u64 dur = ts[0] * 1000000000ULL + ts[1];
    u64 mono = sys_clock(1), wake;
    if (absolute) {
        u64 real = sys_clock(0);
        wake = (clk == 0 || clk == 5) ? mono + (dur > real ? dur - real : 0) : dur;
        if (wake <= mono) return 0;
    } else {
        if (!dur) return 0;
        wake = mono + dur;
    }
    p->blk = BLK_SLEEP;
    p->wake_ns = wake;
    arm_timer();
    return NOREPLY;                                      /* parked until the timer message arrives */
}

static long do_clock_gettime(u64 tid, long clk, u64 ubuf) {
    u64 ns;
    if (clk == 0 || clk == 5) ns = sys_clock(0);                       /* REALTIME(_COARSE) */
    else if (clk == 1 || clk == 4 || clk == 6 || clk == 7) ns = sys_clock(1);   /* MONOTONIC, RAW, COARSE, BOOTTIME */
    else return -EINVAL;
    u64 ts[2] = { ns / 1000000000ULL, ns % 1000000000ULL };
    return copy_out(tid, ubuf, ts, 16) < 0 ? -EFAULT : 0;
}

static long do_sysinfo(u64 tid, u64 ubuf) {                          /* memory numbers are placeholders */
    u8 b[112];
    zero(b, sizeof b);
    put64(b, 0, sys_clock(1) / 1000000000ULL); /* uptime */
    put64(b, 32, 32ULL << 20);                 /* totalram */
    put64(b, 40, 16ULL << 20);                 /* freeram */
    b[80] = 1;                                 /* procs */
    put32(b, 104, 1);                          /* mem_unit */
    return copy_out(tid, ubuf, b, sizeof b) < 0 ? -EFAULT : 0;
}

/* ---- memory: pages are made here, then moved into the client -------------------------------- */
static int map_zero(u64 tid, u64 va, u64 pages, int writable) {
    for (u64 done = 0; done < pages; ) {
        u64 c = pages - done > 512 ? 512 : pages - done;
        long s = sys_mmap(0, c, PROT_WRITE);                 /* zeroed by the kernel */
        if (s == -1) { lx_unmap(tid, va, done); return -1; }
        long r = lx_map(tid, va + done * 4096, (u64)s, c, writable ? PROT_WRITE : 0);
        sys_munmap((u64)s, c);                               /* the client keeps its own reference */
        if (r < 0) { lx_unmap(tid, va, done); return -1; }
        done += c;
    }
    return 0;
}

static long do_brk(struct proc *p, u64 tid, u64 addr) {
    if (addr == 0 || addr < p->brk_start || addr > BRK_LIMIT) return (long)p->brk_cur;
    u64 want = page_up(addr);
    if (want > p->brk_mapped_end) {
        if (map_zero(tid, p->brk_mapped_end, (want - p->brk_mapped_end) / 4096, 1) < 0)
            return (long)p->brk_cur;
    } else if (want < p->brk_mapped_end) {
        lx_unmap(tid, want, (p->brk_mapped_end - want) / 4096);
    }
    p->brk_mapped_end = want;
    p->brk_cur = addr;
    return (long)addr;
}

static long do_mmap(struct proc *p, u64 tid, u64 addr, u64 len, u64 prot, u64 flags) {
    if (!(flags & MAP_ANONYMOUS)) return -ENODEV;            /* file-backed mappings: later */
    if (!len) return -EINVAL;
    u64 pages = page_up(len) / 4096, va;
    if (pages > 4096) return -ENOMEM;
    if (flags & MAP_FIXED) {
        if ((addr & 0xFFF) || addr < UVIRT_MMAP_BASE || addr + pages * 4096 > UVIRT_MMAP_END) return -EINVAL;
        lx_unmap(tid, addr, pages);                          /* MAP_FIXED replaces what was there */
        va = addr;
    } else {
        if (p->mmap_next + pages * 4096 > UVIRT_MMAP_END) return -ENOMEM;
        va = p->mmap_next;                                   /* simple bump allocator for now */
        p->mmap_next += pages * 4096;
    }
    if (map_zero(tid, va, pages, (prot & 2) != 0) < 0) return -ENOMEM;
    return (long)va;
}

static long do_munmap(u64 tid, u64 addr, u64 len) {
    if ((addr & 0xFFF) || !len || addr < UVIRT_MMAP_BASE) return -EINVAL;
    u64 pages = page_up(len) / 4096;
    if (addr + pages * 4096 > UVIRT_MMAP_END || pages > 4096) return -EINVAL;
    lx_unmap(tid, addr, pages);
    return 0;
}

static long do_uname(u64 tid, u64 buf) {
    static char u[6 * 65];
    zero(u, sizeof u);
    const char *f[5] = { "Linux", "microkernel", "6.0.0-compat", "#1", "x86_64" };
    for (int i = 0; i < 5; i++) for (int j = 0; f[i][j]; j++) u[i * 65 + j] = f[i][j];
    return copy_out(tid, buf, u, sizeof u) < 0 ? -EFAULT : 0;
}

/* ---- processes: pipe, fork, wait, kill, execve -------------------------------------------- */
static long do_pipe(u64 tid, struct proc *p, u64 ufds, u64 flags) {
    int pi = -1;
    for (int i = 0; i < MAXPIPE; i++) if (!pipes[i].used) { pi = i; break; }
    if (pi < 0) return -ENFILE;
    int orr = ofile_alloc();
    if (orr < 0) return -ENFILE;
    ofiles[orr].refs = 1;                                        /* claim it before the next ofile_alloc */
    int ow = ofile_alloc();
    if (ow < 0) { ofiles[orr].refs = 0; return -ENFILE; }
    ofiles[ow].refs = 1;
    int fr = fd_alloc(p, 0);
    if (fr >= 0) p->fd[fr] = orr;
    int fw = fr >= 0 ? fd_alloc(p, 0) : -1;
    if (fw < 0) {
        if (fr >= 0) p->fd[fr] = -1;
        ofiles[orr].refs = 0; ofiles[ow].refs = 0;
        return -EMFILE;
    }
    p->fd[fw] = ow;
    zero(&pipes[pi], sizeof pipes[pi]);
    pipes[pi].used = 1; pipes[pi].readers = 1; pipes[pi].writers = 1;
    ofiles[orr].kind = OF_PIPE_R; ofiles[orr].vh = pi;
    ofiles[ow].kind = OF_PIPE_W;  ofiles[ow].vh = pi;
    p->cloexec[fr] = p->cloexec[fw] = (flags & 0x80000) != 0;     /* O_CLOEXEC */
    int fds[2] = { fr, fw };
    if (copy_out(tid, ufds, fds, 8) < 0) { do_close(p, fr); do_close(p, fw); return -EFAULT; }
    return 0;
}

static long do_fork(u64 tid, u64 flags, u64 stack) {
    if (flags & 0x10000) return -EINVAL;                         /* CLONE_THREAD: no threads yet */
    long c = lx_fork(tid, stack);                                /* a copy of the address space; child resumes with 0 */
    if (c < 0) return -EAGAIN;
    proc_clone(tid, (u64)c);                                     /* no yielding between these two calls */
    return c + 1;                                                /* the child's pid */
}

static long do_wait4(u64 tid, struct proc *p, long pid, u64 ustatus, u64 options) {
    for (int z = 0; z < 16; z++) {
        if (!zombies[z].used || zombies[z].parent != (int)tid) continue;
        if (pid != -1 && pid != zombies[z].pid) continue;
        int st = zombies[z].status, got = zombies[z].pid;
        zombies[z].used = 0;
        if (ustatus && copy_out(tid, ustatus, &st, 4) < 0) return -EFAULT;
        return got;
    }
    int has = 0;
    for (int q = 0; q < 16; q++)
        if (procs[q].used && procs[q].parent == (int)tid && (pid == -1 || pid == q + 1)) has = 1;
    if (!has) return -ECHILD;
    if (options & 1) return 0;                                   /* WNOHANG */
    p->blk = BLK_WAIT; p->blk_buf = ustatus; p->blk_count = (u64)pid;     /* answered when a child exits */
    return NOREPLY;
}

/* Check if sender can signal target (POSIX permission rules) */
static int can_signal(u64 sender_tid, u64 target_tid) {
    if (sender_tid == target_tid) return 1;  /* a process can always signal itself */
    struct proc *sender = &procs[sender_tid];
    struct proc *target = &procs[target_tid];
    /* Root (euid == 0) can signal anyone */
    if (sender->euid == 0) return 1;
    /* Same effective uid can signal */
    if (sender->euid == target->euid) return 1;
    /* Same real uid can signal (for suid programs) */
    if (sender->uid == target->euid) return 1;
    if (sender->uid == target->uid) return 1;
    return 0;
}

static long do_kill(u64 tid, long pid, long sig) {
    if (sig < 0 || sig > 64) return -EINVAL;
    if (sig == 0) {                                              /* existence check */
        if (pid > 0) {
            u64 t = (u64)pid - 1;
            if (t >= 16 || !procs[t].used) return -ESRCH;
        } else if (pid == -1) {                                  /* -1 means all processes */
            int found = 0;
            for (u64 t = 0; t < 16; t++) if (procs[t].used) { found = 1; break; }
            if (!found) return -ESRCH;
        } else if (pid < -1) {                                   /* negative PID: process group */
            int pgrp = -pid;
            int found = 0;
            for (u64 t = 0; t < 16; t++) if (procs[t].used && procs[t].pgrp == pgrp) { found = 1; break; }
            if (!found) return -ESRCH;
        } else {                                                 /* pid == 0: current process group */
            int pgrp = procs[tid].pgrp;
            int found = 0;
            for (u64 t = 0; t < 16; t++) if (procs[t].used && procs[t].pgrp == pgrp) { found = 1; break; }
            if (!found) return -ESRCH;
        }
        return 0;
    }
    /* SIGKILL and SIGSTOP cannot be caught/blocked/ignored */
    if (sig == SIGKILL || sig == SIGSTOP) {
        /* These signals are always allowed if the target exists */
    } else if (sig == 17 || sig == 18 || sig == 19 || sig == 20 || sig == 21 || sig == 22 || sig == 23 || sig == 28) {
        return 0;                                                /* ignored by default: SIGCHLD, SIGCONT, stops, SIGURG, SIGWINCH */
    }

    if (pid > 0) {                                               /* specific PID */
        u64 t = (u64)pid - 1;
        if (t >= 16 || !procs[t].used) return -ESRCH;
        /* Permission check */
        if (!can_signal(tid, t)) return -EPERM;
        if (sig == SIGKILL && t != tid) { kill_now(t, SIGKILL); return 0; }
        queue_signal(t, (int)sig);
        return t == tid ? NOREPLY : 0;
    } else if (pid == -1) {                                      /* all processes (except init) */
        for (u64 t = 0; t < 16; t++) {
            if (procs[t].used && t != tid && can_signal(tid, t)) {
                if (sig == SIGKILL) kill_now(t, SIGKILL);
                else queue_signal(t, (int)sig);
            }
        }
        return 0;
    } else if (pid < -1) {                                       /* process group */
        int pgrp = -pid;
        for (u64 t = 0; t < 16; t++) {
            if (procs[t].used && procs[t].pgrp == pgrp && can_signal(tid, t)) {
                if (sig == SIGKILL && t != tid) kill_now(t, SIGKILL);
                else queue_signal(t, (int)sig);
            }
        }
        return 0;
    } else {                                                     /* pid == 0: current process group */
        int pgrp = procs[tid].pgrp;
        for (u64 t = 0; t < 16; t++) {
            if (procs[t].used && procs[t].pgrp == pgrp && can_signal(tid, t)) {
                if (sig == SIGKILL && t != tid) kill_now(t, SIGKILL);
                else queue_signal(t, (int)sig);
            }
        }
        return 0;
    }
}

static long copy_str(u64 tid, u64 uva, char *out, u64 max) {     /* a NUL-terminated string of at most max bytes */
    u64 n = 0;
    for (;;) {
        u64 chunk = 4096 - ((uva + n) & 4095);
        if (chunk > 64) chunk = 64;
        if (n + chunk > max) chunk = max - n;
        if (!chunk) return -ENAMETOOLONG;
        if (lx_copy(tid, uva + n, (u64)(out + n), chunk, 0) < 0) return -EFAULT;
        for (u64 i = 0; i < chunk; i++) if (!out[n + i]) return 0;
        n += chunk;
    }
}

static long do_execve(struct proc *p, u64 tid, u64 upath, u64 uargv, u64 uenvp) {
    char abs[PATHMAX];
    long e = resolve(p, tid, AT_FDCWD, upath, abs);
    if (e < 0) return e;
    struct node n;
    e = lookup(abs, &n);
    if (e < 0) return e;
    if (n.type != N_FILE || !(n.mode & 0111)) return -EACCES;
    if (pm_id < 0) pm_id = ns_lookup("procmgr");
    long rq_ = sys_mmap(0, 1, PROT_WRITE);                       /* the request page: strings in, results out */
    if (rq_ == -1) return -ENOMEM;
    char *rq = (char *)rq_;
    u64 off = 64, argc = 0, envc = 0, pl = slen(abs) + 1;
    mem_copy(rq + off, abs, pl);
    off += pl;
    for (int pass = 0; pass < 2; pass++) {                       /* argv, then envp */
        u64 vec = pass ? uenvp : uargv;
        for (int i = 0; vec && i < 32; i++) {
            u64 sp;
            if (copy_in(tid, &sp, vec + 8 * (u64)i, 8) < 0) { sys_munmap((u64)rq, 1); return -EFAULT; }
            if (!sp) break;
            long r = copy_str(tid, sp, rq + off, 4096 - off);
            if (r < 0) { sys_munmap((u64)rq, 1); return r == -ENAMETOOLONG ? -E2BIG : r; }
            off += slen(rq + off) + 1;
            if (pass) envc++; else argc++;
        }
        if (!pass && !argc) {                                    /* argv was empty: use the path as argv[0] */
            if (off + pl > 4096) { sys_munmap((u64)rq, 1); return -E2BIG; }
            mem_copy(rq + off, abs, pl); off += pl; argc = 1;
        }
    }
    struct msg m;
    sys_send_pages((u64)pm_id, PM_EXEC_LINUX, argc | (envc << 16), 0, (u64)rq, 1, 1);   /* procmgr builds the new image */
    sys_recv_from(&m, (u64)pm_id);
    long status = (long)m.a;
    u64 *hdr = (u64 *)rq;
    u64 ntid = hdr[0], entry = hdr[1], rsp = hdr[2], iend = hdr[3];
    sys_munmap((u64)rq, 1);
    if (status < 0) return status;
    for (int i = 0; i < MAXFD; i++) if (p->fd[i] >= 0 && p->cloexec[i]) do_close(p, i);   /* close-on-exec */
    if (lx_exec(tid, ntid, entry, rsp) < 0) return -ENOMEM;      /* swap the new image in and run it */
    p->brk_start = p->brk_mapped_end = p->brk_cur = iend;
    p->mmap_next = UVIRT_MMAP_BASE;
    p->in_pos = p->in_len = 0;
    return NOREPLY;                                              /* the client is already running the new program */
}

/* setpgid: set process group */
static long do_setpgid(u64 tid, struct proc *p, long pid, long pgid) {
    (void)p;
    u64 target_tid;
    if (pid == 0) {
        target_tid = tid;
    } else if (pid > 0 && pid <= 16) {
        target_tid = (u64)pid - 1;
    } else {
        return -ESRCH;
    }
    if (target_tid >= 16 || !procs[target_tid].used) return -ESRCH;
    if (procs[target_tid].parent != (long)tid && target_tid != tid) return -EPERM;

    long new_pgrp;
    if (pgid == 0) {
        new_pgrp = (long)target_tid + 1;
    } else if (pgid > 0 && pgid <= 16) {
        new_pgrp = pgid;
    } else {
        return -EINVAL;
    }
    procs[target_tid].pgrp = new_pgrp;
    return 0;
}

/* getpgrp: get process group of calling process */
static long do_getpgrp(u64 tid) {
    return (long)procs[tid].pgrp;
}

/* setsid: create a new session and become session leader */
static long do_setsid(u64 tid, struct proc *p) {
    if (p->pgrp == p->session) return -EPERM;  /* already a session leader */
    p->session = (int)tid + 1;
    p->pgrp = (int)tid + 1;
    p->tty_pgrp = 0;  /* lose controlling terminal */
    return (long)tid + 1;
}

/* getsid: get session ID */
static long do_getsid(u64 tid, long pid) {
    u64 target_tid;
    if (pid == 0) {
        target_tid = tid;
    } else if (pid > 0 && pid <= 16) {
        target_tid = (u64)pid - 1;
    } else {
        return -ESRCH;
    }
    if (target_tid >= 16 || !procs[target_tid].used) return -ESRCH;
    return (long)procs[target_tid].session;
}

/* tcsetpgrp: set foreground process group on controlling terminal */
static long do_tcsetpgrp(u64 tid, struct proc *p, long fd, long pgid) {
    if (fd < 0 || fd >= MAXFD) return -EBADF;
    int ofd = p->fd[fd];
    if (ofd < 0 || ofd >= MAXOF) return -EBADF;
    struct ofile *of = &ofiles[ofd];
    if (of->kind != OF_CONIN && of->kind != OF_CONOUT) return -ENOTTY;
    if (pgid <= 0) return -EINVAL;
    /* Check if the process group exists */
    int found = 0;
    for (u64 t = 0; t < 16; t++) {
        if (procs[t].used && procs[t].pgrp == pgid) { found = 1; break; }
    }
    if (!found) return -ESRCH;
    p->tty_pgrp = pgid;
    /* Update global foreground_pgrp if this is the controlling tty */
    if (foreground_pgrp == p->tty_pgrp) {
        foreground_pgrp = pgid;
    }
    return 0;
}

/* ioctl: handle terminal ioctls (TCGETS, TIOCGWINSZ, etc.) */
static long do_ioctl(u64 tid, struct proc *p, long fd, long request, u64 arg) {
    if (fd < 0 || fd >= MAXFD) return -EBADF;
    int ofd = p->fd[fd];
    if (ofd < 0 || ofd >= MAXOF) return -EBADF;
    struct ofile *of = &ofiles[ofd];
    if (of->kind != OF_CONIN && of->kind != OF_CONOUT) return -ENOTTY;

    /* Terminal ioctl request codes (x86_64 Linux) */
    #define TCGETS       0x5401
    #define TCSETS       0x5402
    #define TCSETSW      0x5403
    #define TCSETSF      0x5404
    #define TCGETA       0x5405
    #define TCSETA       0x5406
    #define TCSETAW      0x5407
    #define TCSETAF      0x5408
    #define TCSBRK       0x5409
    #define TCXONC       0x540A
    #define TCFLSH       0x540B
    #define TIOCGWINSZ   0x5413
    #define TIOCSWINSZ   0x5414
    #define TIOCGPGRP    0x540F
    #define TIOCSPGRP    0x5410

    switch (request) {
    case TCGETS:
    case TCGETA: {
        /* Return current terminal settings - we use a minimal termios */
        struct {
            u32 c_iflag;    /* input modes */
            u32 c_oflag;    /* output modes */
            u32 c_cflag;    /* control modes */
            u32 c_lflag;    /* local modes */
            u8 c_cc[32];    /* control chars */
        } termios;
        zero(&termios, sizeof(termios));
        /* Basic cooked mode: ICANON | ECHO | ISIG */
        termios.c_iflag = 0x2500;  /* ICRNL | IXON | IMAXBEL */
        termios.c_oflag = 0x5;     /* OPOST | ONLCR */
        termios.c_cflag = 0x4BF;   /* B38400 | CS8 | CREAD | HUPCL */
        termios.c_lflag = 0x8A3B;  /* ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN */
        termios.c_cc[0] = 3;       /* VINTR = Ctrl-C */
        termios.c_cc[1] = 28;      /* VQUIT = Ctrl-\ */
        termios.c_cc[2] = 127;     /* VERASE = DEL */
        termios.c_cc[3] = 21;      /* VKILL = Ctrl-U */
        termios.c_cc[4] = 4;       /* VEOF = Ctrl-D */
        termios.c_cc[5] = 0;       /* VTIME */
        termios.c_cc[6] = 1;       /* VMIN */
        termios.c_cc[7] = 0;       /* VSWTC */
        termios.c_cc[8] = 26;      /* VSTART = Ctrl-Q */
        termios.c_cc[9] = 19;      /* VSTOP = Ctrl-S */
        termios.c_cc[10] = 18;     /* VSUSP = Ctrl-Z */
        termios.c_cc[11] = 0;      /* VEOL */
        termios.c_cc[12] = 0;      /* VREPRINT */
        termios.c_cc[13] = 0;      /* VDISCARD */
        termios.c_cc[14] = 0;      /* VWERASE */
        termios.c_cc[15] = 22;     /* VLNEXT = Ctrl-V */
        termios.c_cc[16] = 0;      /* VEOL2 */
        if (copy_out(tid, arg, &termios, sizeof(termios)) < 0) return -EFAULT;
        return 0;
    }
    case TIOCGWINSZ: {
        /* Return window size */
        struct {
            u16 ws_row;
            u16 ws_col;
            u16 ws_xpixel;
            u16 ws_ypixel;
        } ws;
        ws.ws_row = 24;
        ws.ws_col = 80;
        ws.ws_xpixel = 0;
        ws.ws_ypixel = 0;
        if (copy_out(tid, arg, &ws, sizeof(ws)) < 0) return -EFAULT;
        return 0;
    }
    case TIOCGPGRP: {
        /* Get foreground process group */
        if (p->tty_pgrp == 0) return -ENOTTY;
        if (copy_out(tid, arg, &p->tty_pgrp, sizeof(p->tty_pgrp)) < 0) return -EFAULT;
        return 0;
    }
    case TIOCSPGRP: {
        /* Set foreground process group - same as tcsetpgrp */
        long pgid;
        if (copy_in(tid, &pgid, arg, sizeof(pgid)) < 0) return -EFAULT;
        return do_tcsetpgrp(tid, p, fd, pgid);
    }
    default:
        return -ENOTTY;
    }
}

static void log_unimpl(u64 nr) {
    char line[40], *p = line;
    const char *s = "[lx] ENOSYS nr=";
    while (*s) *p++ = *s++;
    p = put_u64(p, nr);
    *p++ = '\n';
    emit(line, (u64)(p - line));
}

/* ---- one Linux syscall ---------------------------------------------------------------------------- */
static void handle(u64 tid) {
    struct lx_regs r;
    if (lx_getregs(tid, &r) < 0) return;                     /* the client died meanwhile */
    struct proc *p = &procs[tid];
    long ret = -ENOSYS;
    switch (r.nr) {
    /* files */
    case 0:   ret = do_read(tid, p, (long)r.a0, r.a1, r.a2, 0, 0); break;
    case 1:   ret = do_write(tid, p, (long)r.a0, r.a1, r.a2); break;
    case 17:  ret = do_read(tid, p, (long)r.a0, r.a1, r.a2, 1, r.a3); break;       /* pread64 */
    case 20:  ret = do_writev(tid, p, (long)r.a0, r.a1, r.a2); break;
    case 2:   ret = do_openat(p, tid, AT_FDCWD, r.a0, r.a1); break;
    case 257: ret = do_openat(p, tid, (long)r.a0, r.a1, r.a2); break;
    case 3:   ret = do_close(p, (long)r.a0); break;
    case 8:   ret = do_lseek(p, (long)r.a0, (long)r.a1, (long)r.a2); break;
    case 32:  ret = do_dup(p, (long)r.a0, -1, 0, 0); break;
    case 33:  ret = do_dup(p, (long)r.a0, (long)r.a1, 0, 0); break;
    case 292: ret = r.a0 == r.a1 ? -EINVAL : do_dup(p, (long)r.a0, (long)r.a1, 0, (r.a2 & 0x80000) != 0); break;   /* dup3 */
    case 72:  ret = do_fcntl(p, (long)r.a0, (long)r.a1, (long)r.a2); break;
    case 217: ret = do_getdents(tid, p, (long)r.a0, r.a1, r.a2); break;
    case 4: case 6:  ret = do_stat_path(tid, p, AT_FDCWD, r.a0, r.a1); break;      /* stat, lstat */
    case 5:   ret = do_fstat(tid, p, (long)r.a0, r.a1); break;
    case 262: ret = do_newfstatat(tid, p, (long)r.a0, r.a1, r.a2, r.a3); break;
    case 21:  ret = do_access(tid, p, AT_FDCWD, r.a0, r.a1); break;
    case 269: ret = do_access(tid, p, (long)r.a0, r.a1, r.a2); break;              /* faccessat */
    case 89:  ret = do_readlink(tid, p, AT_FDCWD, r.a0); break;
    case 267: ret = do_readlink(tid, p, (long)r.a0, r.a1); break;
    case 79:  ret = do_getcwd(tid, p, r.a0, r.a1); break;
    case 80:  ret = do_chdir(tid, p, r.a0); break;
    case 137: ret = do_statfs(tid, r.a1); break;
    case 138: ret = fd_get(p, (long)r.a0) ? do_statfs(tid, r.a1) : -EBADF; break;  /* fstatfs */
    /* file mutation operations - route to ramfs for writable paths */
    case 76:   ret = do_truncate_path(tid, p, AT_FDCWD, r.a0, r.a1); break;           /* truncate */
    case 77:   ret = do_ftruncate(tid, p, (long)r.a0, r.a1); break;                   /* ftruncate */
    case 82:   ret = do_renameat(tid, p, AT_FDCWD, r.a0, AT_FDCWD, r.a1); break;       /* rename */
    case 83:   ret = do_mkdirat(tid, p, AT_FDCWD, r.a0, r.a1); break;                 /* mkdir */
    case 84:   ret = do_rmdir(tid, p, AT_FDCWD, r.a0); break;                         /* rmdir */
    case 87:   ret = do_unlinkat(tid, p, AT_FDCWD, r.a0, 0); break;                   /* unlink */
    case 90:   ret = -EROFS; break;                                                    /* chmod */
    case 258:  ret = do_mkdirat(tid, p, (long)r.a0, r.a1, r.a2); break;               /* mkdirat */
    case 259:  ret = -EROFS; break;                                                    /* mknodat */
    case 260:  ret = -EROFS; break;                                                    /* fchownat */
    case 263:  ret = do_unlinkat(tid, p, (long)r.a0, r.a1, r.a2); break;               /* unlinkat */
    case 264:  ret = do_renameat(tid, p, (long)r.a0, r.a1, (long)r.a2, r.a3); break;   /* renameat */
    /* the filesystem is read-only for other mutation ops */
    case 85: case 86: case 88: case 91: case 92: case 93: case 94:
    case 133: case 265: case 266: case 268: case 280: case 316: case 326:
              ret = -EROFS; break;
    /* memory */
    case 9:   ret = do_mmap(p, tid, r.a0, r.a1, r.a2, r.a3); break;
    case 11:  ret = do_munmap(tid, r.a0, r.a1); break;
    case 12:  ret = do_brk(p, tid, r.a0); break;
    case 10: case 28: ret = 0; break;                        /* mprotect, madvise: not enforced yet */
    /* process and system */
    case 13:  ret = do_rt_sigaction(tid, p, (long)r.a0, r.a1, r.a2, r.a3); break;   /* rt_sigaction */
    case 14:  ret = do_rt_sigprocmask(tid, p, (long)r.a0, r.a1, r.a2, r.a3); break; /* rt_sigprocmask */
    case 15:  ret = do_rt_sigreturn(tid, p); break;                                   /* rt_sigreturn */
    case 16:  ret = do_ioctl(tid, p, (long)r.a0, (long)r.a1, r.a2); break;            /* ioctl */
    case 39: case 186: case 218: ret = (long)tid + 1; break; /* getpid, gettid, set_tid_address */
    case 110: ret = p->parent >= 0 ? (long)p->parent + 1 : 1; break;   /* getppid */
    case 22:  ret = do_pipe(tid, p, r.a0, 0); break;
    case 293: ret = do_pipe(tid, p, r.a0, r.a1); break;                              /* pipe2 */
    case 56:  ret = do_fork(tid, r.a0, r.a1); break;                                 /* clone */
    case 57: case 58: ret = do_fork(tid, 0, 0); break;                               /* fork, vfork (no shared memory) */
    case 59:  ret = do_execve(p, tid, r.a0, r.a1, r.a2); break;
    case 61:  ret = do_wait4(tid, p, (long)r.a0, r.a1, r.a2); break;
    case 62:  ret = do_kill(tid, (long)r.a0, (long)r.a1); break;
    case 109: ret = do_setpgid(tid, p, (long)r.a0, (long)r.a1); break;                /* setpgid */
    case 111: ret = do_getpgrp(tid); break;                                         /* getpgrp */
    case 121: ret = (long)procs[tid].pgrp; break;                                   /* getpgid */
    case 112: ret = do_setsid(tid, p); break;                                       /* setsid */
    case 124: ret = do_getsid(tid, (long)r.a0); break;                              /* getsid */
    case 24:  ret = 0; break;                                                        /* sched_yield */
    case 102: case 104: case 107: case 108: ret = 0; break;  /* get[e]uid / get[e]gid */
    case 115: ret = 0; break;                                /* getgroups: none */
    case 95:  ret = 022; break;                              /* umask: returns the previous mask */
    case 99:  ret = do_sysinfo(tid, r.a0); break;
    case 158: ret = r.a0 == 0x1002 ? (lx_setfs(tid, r.a1) < 0 ? -EINVAL : 0) : -EINVAL; break;  /* arch_prctl(SET_FS) */
    case 63:  ret = do_uname(tid, r.a0); break;
    case 228: ret = do_clock_gettime(tid, (long)r.a0, r.a1); break;                  /* clock_gettime */
    case 96: {                                               /* gettimeofday */
        u64 ns = sys_clock(0), tv[2] = { ns / 1000000000ULL, (ns % 1000000000ULL) / 1000 };
        ret = r.a0 && copy_out(tid, r.a0, tv, 16) < 0 ? -EFAULT : 0;
        break;
    }
    case 201: {                                              /* time */
        u64 sec = sys_clock(0) / 1000000000ULL;
        ret = r.a0 && copy_out(tid, r.a0, &sec, 8) < 0 ? -EFAULT : (long)sec;
        break;
    }
    case 35:  ret = do_nanosleep(tid, p, r.a0, 0, 1); break;                          /* nanosleep */
    case 230: ret = do_nanosleep(tid, p, r.a2, (r.a1 & 1) != 0, (long)r.a0); break;   /* clock_nanosleep */
    case 273: ret = 0; break;                                /* set_robust_list */
    case 60: case 231:                                       /* exit / exit_group: no reply */
        p->exited = 1;
        p->exit_status = (int)((r.a0 & 0xFF) << 8);
        lx_kill(tid);
        return;
    default:  log_unimpl(r.nr); break;
    }
    if (ret == NOREPLY) return;                              /* parked, or already running something else */
    /* Deliver any pending signals before returning to user mode */
    deliver_signal(tid);
    lx_reply(tid, ret);
}

void _start(void) {
    /* init binds the "linux" service name to this task (the name is not this program's name),
     * so there is nothing to register here: only a task's own program name may be claimed. */
    console = (u64)ns_lookup("console");
    vfs = (u64)ns_lookup("vfs");
    ramfs = (u64)ns_lookup("ramfs");
    sys_watch();                                             /* learn when clients die */
    boot_sec = sys_clock(0) / 1000000000ULL;
    iobuf = (char *)sys_mmap(0, 8, PROT_WRITE);
    namebuf = (char *)sys_mmap(0, 1, PROT_WRITE);
    of_in = ofile_alloc();  ofiles[of_in].kind = OF_CONIN;   ofiles[of_in].refs = 1; ofiles[of_in].vh = -1;
    of_out = ofile_alloc(); ofiles[of_out].kind = OF_CONOUT; ofiles[of_out].refs = 1; ofiles[of_out].vh = -1;
    for (;;) {
        struct msg m;
        sys_recv(&m);
        if (m.from == KERNEL_FROM) {
            if (m.tag == MSG_LX_SYSCALL) handle(m.a);
            else if (m.tag == MSG_LX_NEWPROC && m.a < 16) proc_init(m.a, m.b);   /* procmgr started a Linux task */
            else if (m.tag == MSG_TASK_DIED && m.a < 16) proc_exit(m.a);
            else if (m.tag == MSG_TIMER) timer_fired();           /* a sleeper's time has come */
        } else if (m.tag == CON_SIGINT) {      /* Ctrl-C from console: send SIGINT to foreground process group */
            send_signal_to_pgrp(foreground_pgrp, SIGINT);
        }
    }
}
