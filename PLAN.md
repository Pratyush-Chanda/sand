# SAND development plan

This roadmap separates work that belongs to the existing native OS from longer-term compatibility ambitions. It is based on the supplied source snapshot and the chronological project screenshots. A checked item should only be marked complete after implementation and relevant tests have been rerun against the current source checkout.

## Baseline

The supplied source archive is dated 14 November 2026. The supplied development screenshots run through 12 December 2026. The source tree documents a working x86-64 microkernel, separate native userspace services, an initrd-backed read-only VFS, a Linux syscall server, an interactive serial shell, process operations, and timer/clock support.

The source tree is not included in this documentation-only package. The implementation baseline remains the separately supplied `microkernel.tar.gz`.

## Phase 0 — establish a reproducible baseline

- [ ] Extract the original source archive into a clean working tree.
- [ ] Record the source archive checksum and the exact compiler, assembler, linker, Make, QEMU and optional musl tool versions.
- [ ] Run a clean build and record the result.
- [ ] Run the scripted BIOS/QEMU boot and the interactive serial-shell boot.
- [ ] Run the native task tests, Linux process tests, Toybox command checks and clock/scheduling tests documented in `docs/linux-syscalls.md`.
- [ ] Run the UEFI/QEMU path where GRUB EFI modules, mtools and OVMF are available.
- [ ] Pin the Toybox revision used for builds; the supplied helper fetches the upstream `master` branch rather than a fixed commit.
- [ ] Record actual results separately from historical results in the source documentation.

## Phase 1 — writable filesystem

This is the most useful next native-OS capability because the existing VFS is read-only and many ordinary application workflows require mutation.

- [ ] Design the writable filesystem service while keeping filesystem policy in userspace.
- [ ] Start with a bounded in-memory filesystem and document its persistence boundary.
- [ ] Add create, write, truncate, unlink, rename and directory-mutation operations to the VFS protocol.
- [ ] Define behaviour for permissions, ownership, timestamps, quotas, open handles and failure cases.
- [ ] Add native and Linux-personality tests for success paths, invalid requests and resource exhaustion.
- [ ] Enable shell workflows such as output redirection and basic file-management commands.
- [ ] Decide separately whether and when to add persistent block storage.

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

## Definition of done

For each feature, require:

- a documented interface and ownership boundary;
- positive and negative tests, including invalid input and resource exhaustion where relevant;
- regression coverage for affected existing functionality;
- QEMU reproduction steps and recorded output;
- updated syscall and security documentation;
- an explicit statement of what has and has not been verified.

Compilation alone is not sufficient evidence that a feature is complete.
