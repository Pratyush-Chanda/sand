# Linux syscalls: what Toybox needs and where we are

How the list was measured: a static musl build of Toybox (`tools/build-toybox.sh`) was run under
`strace -f` for 40 common commands. Result: **45 distinct syscalls** (44 that the OS must provide;
`execve` is just the host starting the binary). The Linux server logs `[lx] ENOSYS nr=N` for any syscall
it does not implement, which is the work queue for new programs.

## Status: all 44 are handled
| Area | Syscalls | How |
|------|----------|-----|
| Startup / runtime | `arch_prctl`, `set_tid_address`, `brk`, `mmap`, `munmap`, `rt_sigaction`, `rt_sigprocmask`, `umask`, `exit_group` | `mmap` is anonymous-only; `rt_sigaction`/`rt_sigprocmask`/`rt_sigreturn` implemented with signal frame on user stack; `umask` is a fixed 022 |
| Identity | `getuid`, `geteuid`, `getgid`, `getegid`, `getgroups`, `uname` | everything is uid/gid 0 (root); no supplementary groups |
| Open files | `open`, `openat`, `close`, `read`, `lseek`, `fcntl`, `dup` | per-process table of 32 descriptors pointing into one shared open-file table, so `dup` shares the offset |
| File information | `stat`, `fstat`, `lstat`, `newfstatat`, `readlink`, `readlinkat`, `access`, `faccessat`, `statfs` | from the VFS (type, size, permission bits); no symlinks, so `readlink` is `EINVAL`; all times are 0 |
| Directories | `getdents64`, `getcwd` | `.` and `..` are added; `chdir` also works |
| Changing files | `unlinkat`, `rmdir`, `rename`, `mkdirat`, `truncate`, `ftruncate`, `utimensat`, `copy_file_range` | ramfs paths (/tmp, /var, /home, /root, created by ramfs at boot) are writable; initrd paths fail with `EROFS`; `truncate`/`ftruncate` extending a file zero-fill the new bytes |
| System | `sysinfo`, `write`, `writev`, `ioctl` | `sysinfo` memory numbers are placeholders (uptime is real); `write*` go to the console, which filters control characters out of program output (they are printed as `?`); `read` on fd 0 returns keyboard lines from the serial console (Ctrl-D ends input); `ioctl` at nr 16 (`__NR_ioctl`, matches the x86-64 ABI header) handles `TCGETS`/`TCGETA` (a minimal cooked-mode termios), `TIOCGWINSZ` and `TIOCGPGRP`/`TIOCSPGRP`; other requests are `ENOTTY` |

### Processes (added after the first 44)
| Syscalls | How |
|----------|-----|
| `fork`, `vfork`, `clone` (without `CLONE_THREAD`) | the kernel copies the program's memory (writable pages copied, read-only ones shared); `vfork` is a plain fork, so the child does not share memory |
| `execve` | `procmgr` builds the new image; the kernel swaps it into the running task, keeping the pid and descriptors; close-on-exec is honoured. A missing file gives `ENOENT` and a file without the executable bit gives `EACCES`; an executable file that is not a loadable image gives `ENOEXEC`, and so does an image whose segments do not fit the code window — a broken image is refused as such, not as a memory error |
| `wait4` (`waitpid`, `wait`) | exit codes and "killed by signal N"; zombies kept until the parent waits; `WNOHANG` works |
| `pipe`, `pipe2` | 4 KiB pipes; a reader waits for data or end-of-file, a writer waits when the pipe is full |
| `kill` | signals are delivered to process or process group; default actions (terminate, ignore) and custom handlers via `rt_sigaction`; `SIGKILL`/`SIGSTOP` cannot be caught/blocked |
| `rt_sigaction`, `rt_sigprocmask`, `rt_sigreturn` | full POSIX signal handling: signal dispositions, blocked mask, signal frame setup on user stack, handler invocation |
| `setpgid`, `getpgid`, `getpgrp`, `setsid`, `getsid` | process group tracking; `kill` with negative PID targets process group; Ctrl-C sends `SIGINT` to all processes |
| `getppid`, `sched_yield`, `dup3` | simple versions |

**Syscall numbers:** `linux-tests/syscall-nr-test.c` (a musl program): the mutation syscalls linuxsrv routes to ramfs — `rename`=82, `unlink`=87, `mkdirat`=258, `renameat`=264, `unlinkat`=263 — are checked functionally (create, operate, then verify the path appears or disappears), and the dispatch numbers removed from the table — 54, 118, 119 and 127 — must return `-ENOSYS`. All checks pass on BIOS/QEMU; the dispatch table is asserted statically by `src/tools/check-syscall-nrs.sh` (`make check-syscall-nrs`).

### Time
| Syscalls | How |
|----------|-----|
| `clock_gettime`, `gettimeofday`, `time` | wall clock (UTC) read from the RTC at boot and advanced by the timer; monotonic, raw and boot clocks count from boot. Resolution is 10 ms |
| `nanosleep`, `clock_nanosleep` | the process is parked and woken by a kernel timer; sleepers do not block each other (3 children sleeping 400 ms finish in ~400 ms) |
| file times in `stat` | each file's modification time comes from the initrd archive (the build time); directories and devices show the boot time |

Also provided: `getpid`, `gettid`, `getppid`, `exit`, `mprotect` (no-op), `madvise` (no-op), `pread64`, `dup2`,
`dup3`, `chdir`, `fstatfs`, `set_robust_list`.
Device files `/dev/null`, `/dev/zero`, `/dev/tty` are made up by the Linux server.

## Verified
**Processes:** `linux-tests/proc-test.c` (a musl program, 16 checks): fork and exit status, memory not shared,
pipes (data, end-of-file, 20000 bytes through the 4 KiB pipe with a blocked writer), write to a pipe with no
reader (`EPIPE`), `execve` with output redirected through `dup2` and a pipe, `execve` of a missing and of a
non-executable file, `kill` of a blocked child, `ECHILD` and `ESRCH`, and 40 fork/wait cycles. All pass.
**Toybox's shell:** pipelines (up to 3 stages), `;`, `&&`, `||`, `for`, `$((...))`, variables, subshells,
`cd`, `[ -f ... ]`, `$?`, redirects to `/dev/null` and from files, and running `/linux/hello-musl` through
`execve` all give the right results.

**Time and scheduling** (`proc-test` checks 12 to 14): `nanosleep(250 ms)` takes 250 to 400 ms, the clocks agree, a child
spinning forever does not stop the parent from sleeping and killing it, three sleepers run in parallel. `date` matches
the host clock and `sleep 2` takes two seconds in both BIOS and UEFI boots.

**Files:**
62 read-only Toybox commands (cat, wc, head, tail, sort, grep, sed, cut, nl, tac, fold, od, md5sum, sha1sum,
sha256sum, cksum, cmp, basename, seq, expr, uniq, rev, strings, hexdump, ls in several forms, find, stat, id,
whoami, ...) were run on this OS and on the host against identical files: 57 give byte-identical output
(dates ignored); the other 5 differ only in inode numbers, device numbers, timestamps and a directory link count.

## Still missing
| Area | What | Needs |
|------|------|-------|
| Signals | `SIGPIPE` generation on broken pipe, `alarm`/`setitimer`, job control (stop signals, `tcsetpgrp`) | `SIGPIPE` on write to pipe with no readers; timer signals |
| Threads | `clone` with `CLONE_THREAD`, `futex` | kernel support for several tasks sharing one address space |
| Terminal | `ioctl` TCGETS and raw mode; `tcsetpgrp`/`tcgetpgrp` only reachable via `ioctl` TIOCSPGRP/TIOCGPGRP (standalone syscalls 118/119 removed) | serial line input works (cooked mode only); a real tty layer later |
| Writable filesystem | disk-backed filesystems (ext4, FAT32, squashfs) | block device drivers; new servers |
| Memory | file-backed `mmap`, real `mprotect` | VFS integration; a kernel call |
| Everything else | sockets, `poll`/`select`/`epoll`, `getrandom`, threads (`clone` with `CLONE_THREAD`), futexes | later |
