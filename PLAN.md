# SAND development plan

This roadmap separates work that belongs to the existing native OS from longer-term compatibility ambitions. It is based on the source tree and the chronological project screenshots. A checked item should only be marked complete after implementation and relevant tests have been rerun against the current source checkout.

## Baseline

The source tree is dated 14 November 2026. The development screenshots run through 12 December 2026. The source tree documents a working x86-64 microkernel, separate native userspace services, an initrd-backed read-only VFS, a Linux syscall server, an interactive serial shell, process operations, and timer/clock support.

The implementation is in this repository, under `src/`. Build it from that directory.

## Phase 0 — establish a reproducible baseline

Recorded in `docs/VERIFICATION.md` (2026-12-16 entry).

- [x] Check the working tree against the recorded source hashes in `docs/SOURCE_INVENTORY.md` (`src/tools/check-inventory.sh`; 38 of 38 match).
- [x] Record the git revision and the exact compiler, assembler, linker, Make, QEMU and optional musl tool versions.
- [x] Run a clean build and record the result.
- [x] Run the scripted BIOS/QEMU boot and the interactive serial-shell boot.
- [x] Run the native task tests, Linux process tests, Toybox command checks and clock/scheduling tests documented in `docs/linux-syscalls.md` (the scripted demo and the three `make check-*` targets; the wider interactive Toybox matrix in the "Verified" section was not repeated — see the record).
- [x] Run the UEFI/QEMU path where GRUB EFI modules, mtools and OVMF are available.
- [x] Pin the Toybox revision used for builds; the supplied helper fetches the upstream `master` branch rather than a fixed commit (now pinned to `6a0c0ef5eeb2c43e4feef9781398c1718b8bddcb`).
- [x] Record actual results separately from historical results in the source documentation.

## Phase 1 — writable filesystem

This is the most useful next native-OS capability because the existing VFS is read-only and many ordinary application workflows require mutation.

- [x] Design the writable filesystem service while keeping filesystem policy in userspace.
- [x] Start with a bounded in-memory filesystem and document its persistence boundary.
- [x] Add create, write, truncate, unlink, rename and directory-mutation operations to the VFS protocol.
- [x] Define behaviour for permissions, ownership, timestamps, quotas, open handles and failure cases.
- [x] Add native tests for success paths, invalid requests and resource exhaustion.
- [x] Linux-personality syscall mappings (open, write, unlink, mkdir, rmdir, rename, truncate, ftruncate, unlinkat, renameat, mkdirat, rmdir in linuxsrv.c).
- [ ] Enable shell workflows such as output redirection and basic file-management commands (requires procmgr FD inheritance + shell parsing).
- [ ] Decide separately whether and when to add persistent block storage (deferred to Phase 1b).
- [ ] Known limitation: ramfs allows at most 64 data files (fixed 64 KiB slots in a 4 MiB pool); creation fails cleanly with -ENOMEM once slots are exhausted. Per-file data is capped at 64 KiB.

## Phase 1b — persistent block storage

Persistent block storage through the VirtIO block device, keeping hardware access in the kernel driver and filesystem policy in userspace services.

- [ ] Kernel VirtIO block driver: PCI enumeration, legacy I/O and modern notify paths, virtqueue setup, request submission and completion handling
- [ ] blkdev userspace block-device service with `SPAWN_BLK` capability: BLK_READ/BLK_WRITE/BLK_FLUSH/BLK_IDENTIFY over messages plus page grants for DMA
- [ ] ext4 read-write filesystem service on top of blkdev
- [ ] VFS mount table: device -> filesystem service -> mount point, with path resolution crossing mount boundaries
- [ ] Init integration: start blkdev and ext4fs, bind their core service names, mount rootfs from the block device; launch passes block-device presence through
- [ ] Native tests: identify, read, write, flush; malformed sector ranges, page-crossing buffers and bad pointers; permissions; resource exhaustion
- [ ] BIOS and UEFI boot with the block device; disk.img generated from diskroot/ by the Makefile and not tracked in git

## Phase 2 — Linux signals and terminal semantics

- [ ] Implement real Linux signal actions and masks, including safe signal-frame construction and signal return.
- [ ] Deliver terminal-generated `SIGINT` to the foreground process group so Ctrl-C can interrupt a running program.
- [ ] Define and test process-group and job-control behaviour.
- [ ] Add signal permission checks; the current security notes identify overly broad signal authority.
- [ ] Add the required terminal operations and document the boundary between the current cooked serial input and a fuller TTY layer.
- [ ] Update `docs/linux-syscalls.md` to distinguish fully implemented, partial, placeholder, no-op and unsupported calls.

## Phase 3 — kernel and userspace-server hardening

Work from `SECURITY.md`, addressing the confirmed issues before relying on the system outside an isolated emulator.

- [ ] Prevent a client from indefinitely blocking a core server on a reply send.
- [ ] Replace unrestricted task-watch behaviour with bounded, capability-based lifecycle notifications.
- [ ] Add per-client VFS handle quotas and resource accounting.
- [ ] Restrict core service registration and prevent name impersonation.
- [ ] Replace ambient task-ID IPC authority with explicit endpoint capabilities and generation-safe identifiers.
- [ ] Reduce console I/O privilege to the minimum required for the serial device.
- [ ] Add task, memory and requester quotas.
- [ ] Enforce page permissions, NX/W^X and kernel write protection; evaluate SMEP/SMAP where supported.
- [ ] Add robust exception handling and IST stacks for critical faults.
- [ ] Address predictable `AT_RANDOM`, missing entropy interfaces and boot-image integrity.
- [ ] Review all items in `SECURITY.md`; do not mark issues fixed without tests or documented verification.

## Phase 4 — broader Linux ABI support

- [ ] Implement real `mprotect` and file-backed `mmap` with VFS integration.
- [ ] Add shared-address-space threads, `CLONE_THREAD` and futexes.
- [ ] Implement sockets and readiness APIs such as `poll`, `select` and eventually `epoll` as target applications require them.
- [ ] Improve ELF loading beyond the current static, non-PIE and fixed-address constraints.
- [ ] Improve descriptor, process, identity and terminal semantics.
- [ ] Expand regression testing with a named and reproducible application set.

## Phase 5 — native device and graphical foundations

- [ ] Add a memory-map/framebuffer console path so output is not limited to serial.
- [ ] Add keyboard and pointer input through userspace drivers/services.
- [ ] Establish a stable driver/service model and hardware permission model.
- [ ] Add networking.
- [ ] Build a window server/compositor before expecting desktop application frameworks to work.
- [ ] Define native application interfaces and packaging conventions.

A graphical stack is a substantial project by itself. The screenshots explicitly note that a basic Cocoa-compatible application environment needs a display stack, window server, input and supporting libraries first.

## Phase 6 — Darwin compatibility research

This means implementing interfaces compatible with Darwin/XNU userland, not replacing the project's microkernel with Apple's XNU kernel.

- [ ] Specify the required Mach-style port/IPC, message formats, rights and bootstrap/name-service behaviour.
- [ ] Implement a Mach-O loader and determine the minimum `dyld` requirements.
- [ ] Implement a Darwin personality server for the needed BSD/POSIX and Mach call surfaces.
- [ ] Evaluate reusable Darwin userspace components from projects such as Darling, while auditing their dependencies and licenses.
- [ ] Start with command-line applications; treat Cocoa, AppKit, Metal and broad GUI compatibility as later milestones.

## Phase 7 — Windows applications through Wine/Proton

- [ ] First make the Linux personality sufficiently complete for Wine's Linux-side requirements.
- [ ] Add the missing process, memory, threading, synchronization, filesystem, networking and graphics features needed by a selected Wine workload.
- [ ] Run Wine as userspace software above the Linux personality rather than making Windows-specific mechanisms part of the microkernel.
- [ ] Treat Proton as a later target requiring graphics APIs, GPU/driver support, audio, input and additional runtime facilities.
- [ ] Reassess feasibility against a concrete, tested application set instead of claiming generic Windows compatibility.

## Known gaps

The following gaps are known and intentionally deferred to later phases; none of them is treated as implemented:

- **Writable native filesystem:** ramfs is the only writable filesystem (64 data files, 64 KiB each, 4 MiB pool); creation fails cleanly with `-ENOMEM` once slots are exhausted. No disk-backed filesystem (ext4/FAT32/squashfs) or block device exists yet (Phase 1b).
- **Linux signals:** `SIGPIPE` generation on a broken pipe, `alarm`/`setitimer`, and job control (stop signals, `tcsetpgrp`) are not implemented. `kill`/`rt_sigaction`/`rt_sigreturn` exist but uid/permission checks are deferred (all processes run as uid 0).
- **Threads:** `clone` with `CLONE_THREAD` and futexes are not implemented (no shared-address-space threads).
- **Terminal:** serial input is cooked mode only; `TCSETS`/raw mode and standalone `tcsetpgrp()`/`tcgetpgrp()` syscalls are not available — `ioctl` at nr 16 (`__NR_ioctl`) provides `TCGETS`/`TCGETA`, `TIOCGWINSZ` and `TIOCGPGRP`/`TIOCSPGRP` instead.
- **Networking / readiness:** sockets, `poll`/`select`/`epoll` are not implemented.
- **Memory:** file-backed `mmap` and real `mprotect` are not implemented (`mprotect` is a no-op).
- **Entropy / ASLR:** `getrandom` and `AT_RANDOM` are not sourced from real entropy; there is no ASLR (predictable `AT_RANDOM`, see SECURITY.md S8/S17).
- **Filesystem security:** one client can still exhaust the shared VFS handle table, and mount-forwarded opens bypass the per-client quota (SECURITY.md S3).

## Definition of done

For each feature, require:

- a documented interface and ownership boundary;
- positive and negative tests, including invalid input and resource exhaustion where relevant;
- regression coverage for affected existing functionality;
- QEMU reproduction steps and recorded output;
- updated syscall and security documentation;
- an explicit statement of what has and has not been verified.

Compilation alone is not sufficient evidence that a feature is complete.
