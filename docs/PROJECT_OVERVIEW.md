# SAND project overview

## Purpose

SAND (Sand Ain't No Distro) is a hobby operating-system project being developed around a native x86-64 microkernel. The goal is to own the kernel and core system services, then provide application compatibility through separate userspace environments.

## Current implementation snapshot

The supplied source tree documents a microkernel that boots through Multiboot, with BIOS/QEMU and GRUB/OVMF UEFI/QEMU paths. It creates separate userspace tasks, provides synchronous IPC with page grants, preemptive scheduling, timer/clock support, a ustar initrd and a read-only VFS. A process manager loads native ELF64 programs, and a separate Linux syscall server runs a limited set of static Linux ELF programs. The interactive shell uses the serial console.

The current services include `init`, `console`, `vfs`, `procmgr`, `linuxsrv`, `shell` and `launch`. Toybox can be built as a static musl-linked Linux program and placed in the initrd.

## Core design distinction

SAND is an OS, not a Linux distribution. It does not package an existing Linux kernel as its foundation. It is expected to reuse userland components where appropriate while keeping its own kernel and system-service architecture.

## Compatibility goals

- **Linux:** first compatibility target; the supplied source includes a Linux syscall server.
- **Darwin/XNU interfaces:** long-term userspace compatibility goal involving Mach-style IPC, Mach-O, BSD interfaces and loader/runtime support. It is not an XNU kernel port and is not implemented yet.
- **Windows:** long-term application path through Wine above the Linux personality. Proton is a later and more demanding goal.

## Main constraints

The current VFS is read-only. Full signal delivery, shared-address-space threads/futexes, file-backed mapping, broad Linux ABI coverage, networking, graphics and general device input are incomplete or absent. The security self-review records additional issues. See `STATUS.md`, `linux-syscalls.md` and the root `SECURITY.md`.
