# Implementation status

This document describes the source tree and the state recorded in the project screenshots. It is not a claim that the code was rebuilt or retested for this document; see the evidence categories below.

## Implemented in the source tree

| Area | Status recorded by the source/docs |
|---|---|
| Boot | x86-64 Multiboot v1 boot path; BIOS/QEMU and a GRUB/OVMF UEFI/QEMU path are documented. |
| Kernel | Native microkernel with per-task address spaces, page tables, frame allocation, IPC and task switching. |
| Scheduling | Preemptive round-robin scheduling; 100 Hz PIT and 30 ms time slices are documented. |
| Time | RTC-derived wall clock, monotonic time, timer wakeups and Linux time syscalls are documented. |
| Memory | Anonymous mappings and page grants are present in the documented interface; file-backed mappings are not. |
| Initrd | ustar archive passed to the kernel and exposed through the VFS. |
| VFS | Userspace filesystem server with in-memory writable ramfs (create, write, truncate, unlink, rename, mkdir, rmdir, readdir). |
| Process manager | Native ELF64 loading and task creation from VFS files. |
| Linux personality | Separate Linux syscall server for a constrained subset of x86-64 Linux calls. |
| Processes | `fork`, `vfork`, non-threaded `clone`, `execve`, `wait4`, pipes and related process calls are documented. |
| Console | Serial output and cooked line input/editing; program output is filtered so control characters cannot drive the terminal; Ctrl-C sends `SIGINT`; no graphical console. |
| Shell | Interactive serial prompt; Toybox shell is used for command syntax when Toybox is built and included. |

## Linux program constraints

The source tree documents support for static, non-PIE x86-64 Linux ELF programs linked to load at `0x40000000`. Dynamic linking is not documented as supported. The Linux syscall server handles a selected syscall set; the syscall document notes partial/placeholder semantics, including anonymous-only `mmap`, no-op `mprotect`, incomplete signal handling, read-only file mutations and stub-like terminal/ioctl behaviour.

Toybox is built as a static musl-linked program and placed in the initrd at `/linux/toybox`. The build helper fetches Toybox from the upstream `master` branch, so the exact revision is not reproducible unless it is pinned separately.

## Known missing or incomplete areas

- Persistent storage (block devices, ext4, FAT32, squashfs).
- `SIGPIPE` generation on broken pipe, `alarm`/`setitimer`, job control (stop signals, `tcsetpgrp`).
- Shared-address-space threads, `CLONE_THREAD` and futexes.
- File-backed `mmap` and real `mprotect`.
- More complete TTY semantics, terminal ioctls and proper foreground process group tracking.
- Sockets, readiness APIs and networking.
- Keyboard and pointer device support beyond the current serial input path.
- Framebuffer/graphics, window server and desktop environment.
- Mach/Darwin compatibility, Mach-O and `dyld` support.
- Wine and Proton application support.

The project security review lists additional weaknesses; see `SECURITY.md`.

What was actually run against this checkout, with the tool versions, is recorded in `docs/VERIFICATION.md`.

## Evidence categories

Keep these categories separate when updating this file:

- **Source-present:** implementation exists in the source checkout.
- **Documented test:** source documentation records a test result.
- **Historical screenshot:** the conversation shows a command or result, but the exact test may not have been repeated against the current checkout.
- **Current verification:** a test was rerun against the exact source revision being discussed, with tool versions and output recorded.

A feature should not be upgraded to “verified” based only on the fact that its code exists.
