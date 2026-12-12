# Development history reconstructed from the conversation screenshots

This document is reconstructed from 33 timestamp-named conversation images dated 12 December 2026, whose filenames are listed in `docs/SCREENSHOT_INDEX.md`. It summarises the visible development sequence. It is a historical account of the conversation and the work reported there, not a fresh test report.

## 12:16–12:18 — initial microkernel and scope

The first screenshot describes a minimal x86-64 microkernel booting under QEMU. The early implementation is presented as a small set of boot, kernel and userspace files, with basic task switching/IPC and significant early limitations: shared address space, no preemption and fixed memory. The conversation then explores Wine/Proton and whether the project should attempt XNU.

The architectural clarification that follows is important: build one native microkernel and add compatibility environments in userspace rather than placing Linux, Darwin and Windows-specific policy inside the kernel.

## 12:18–12:21 — Darwin and Windows strategy

The discussion distinguishes porting Apple's XNU kernel from implementing XNU/Darwin-compatible interfaces above SAND. It chooses the latter as a more realistic long-term direction. The Windows route is narrowed to Wine above the Linux personality, with Proton later. Darling is discussed as a possible source of reusable Darwin userspace components, subject to substantial integration work.

The screenshots also establish the principle that the project is an OS, not a distro: the kernel and core services are the project's own, while compatibility layers and userland packages sit above them.

## 12:19–12:24 — address spaces, spawning and ELF loading

The recorded milestones include per-task address spaces, a frame allocator, 4 KiB page tables, task spawning and loading ELF64 programs from an initrd. The screenshots show the project moving from a few hard-coded tasks to separate native userspace programs and a reusable spawn/process path.

Memory mapping and page grants are then added. The screenshots describe tasks mapping anonymous pages and granting pages to another task through IPC, with validation intended to reject out-of-range, writable-to-read-only and otherwise invalid grant operations.

## 12:21–12:26 — userspace services, VFS and boot paths

The project moves services out of the kernel: init/name service, process manager, VFS and clients become userspace tasks. The VFS serves files from the initrd archive. The screenshots describe ELF loading through the process manager and a read-only filesystem interface.

The UEFI path is assembled using GRUB EFI and a FAT image and is tested under OVMF/QEMU. The screenshots also record dependency troubleshooting for GRUB's EFI modules and OVMF package/file paths. Real hardware is explicitly deferred because the system still lacks display, keyboard and full device support.

## 12:26–12:32 — security review and Linux syscall personality

The conversation reviews issues including service-name spoofing, blocking IPC replies, task-slot exhaustion, VFS handle exhaustion, missing preemption and privilege boundaries. A `SECURITY.md` review is added and updated as issues are identified and fixes land.

The Linux personality becomes a separate syscall server. The screenshots describe handling the Linux `syscall` instruction, forwarding requests to the server, supporting a static raw test program and then a musl-linked program. A name collision in a build parameter is also fixed during this stage.

The screenshots record initial Toybox integration and syscall tracing to determine which interfaces common commands need. The project selects Toybox for the command suite and uses musl for static Linux user programs.

## 12:32–12:35 — files, interactive console and process creation

The VFS gains file-descriptor allocation and directory-type checks needed by Toybox. The Linux server maps per-process descriptors to VFS handles, with the existing shared handle table recorded as a resource limitation.

An interactive serial prompt is added with input buffering and line editing. The screenshots show commands being executed through the shell, including Toybox shell syntax when Toybox is present. The shell remains serial-only and cooked-input-oriented.

Process creation is then added to the Linux personality: `fork`, `execve`, `wait4`, pipes and kill/termination behaviour. The screenshots describe a process test suite covering exit status, copied memory, pipes, blocking, exec failure cases, child termination and repeated fork/wait cycles.

## 12:35–12:38 — preemption and timekeeping

The final screenshots describe a 100 Hz timer, round-robin preemption with 30 ms slices, RTC-backed wall clock, monotonic clock and timer-based sleep/wakeup. A spinning child no longer prevents its parent from sleeping or killing it. Tests are reported for sleep accuracy, clock agreement and parallel sleepers under BIOS and UEFI QEMU runs.

The security review marks the no-preemption issue S6 fixed. Other issues remain recorded in `SECURITY.md`.

## End-of-snapshot direction

The source tree and prior handoff analysis identify the read-only VFS as an important practical limitation. A writable filesystem is the recommended next native feature, followed by real signal delivery and terminal/job-control semantics. The wider roadmap then proceeds through hardening, broader Linux ABI work, graphics/device foundations, Darwin compatibility and eventually Wine/Proton.
