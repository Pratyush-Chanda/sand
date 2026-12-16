# Architecture

## Design principle

SAND is intended to be a native operating system with a small microkernel. The kernel provides mechanisms; independent userspace tasks provide higher-level services and policy. Compatibility environments are intended to be peers in userspace, not separate kernels running inside the kernel.

## Current kernel responsibilities

The project README and the development record describe the kernel as handling:

- x86-64 boot and CPU state needed to enter and manage tasks;
- per-task address spaces and page tables;
- physical frame allocation and memory mapping operations;
- synchronous message passing, including page grants;
- task creation, switching, termination and lifecycle notifications;
- preemptive round-robin scheduling using a 100 Hz PIT timer and 30 ms time slices;
- RTC-backed wall-clock initialisation, monotonic time and timer wakeups;
- interrupt handling and a small set of privileged operations.

The security notes refer to a 32 MiB frame pool and 16 task slots in the reviewed snapshot. Treat those as implementation constraints of that snapshot, not architectural requirements for all future versions.

## Current userspace services

| Task / program | Current responsibility documented by the project |
|---|---|
| `init` | Starts the core services and then provides the name service. It binds the core service names (`console`, `vfs`, `procmgr`, `linux`) to the servers it starts; other programs register their own program name. Core service registration and authority are security-sensitive. |
| `console` | Serial output, cooked line input/editing and console interrupt handling. Program output is filtered before it reaches the serial port: control characters are printed as `?`, so a program cannot drive the operator's terminal with escape sequences. It is not a complete terminal or graphical input stack. |
| `vfs` | Read-only file service backed by files in the initrd tar archive. |
| `procmgr` | Reads program files through the VFS, validates ELF images and creates tasks/address spaces. |
| `linuxsrv` | Implements the Linux x86-64 syscall personality for supported programs. |
| `shell` / `launch` | Interactive command interface and scripted demonstration path. |
| Toybox | Optional userspace command suite built as a Linux ELF program against musl. It is not part of the kernel. |

## Current boot and execution path

The source uses a Multiboot v1 kernel entry. The BIOS/QEMU path can load the kernel and initrd through QEMU's Multiboot support. The UEFI path creates a GRUB EFI standalone image and a FAT image containing the EFI loader, kernel ELF and initrd, then boots it under OVMF in QEMU.

The initrd is a ustar archive. Native userspace executables are staged under `/bin`; Linux-personality programs are staged under `/linux`. The VFS exposes the initrd contents read-only. The process manager loads native ELF64 programs. The Linux server handles system calls made by supported Linux ELF programs.

An image is checked before anything of it is mapped: every loadable segment has to start inside the code window and fit in what is left of it, and those bounds are computed without additions that could wrap, so a broken image is refused instead of being loaded outside the window. See `SECURITY.md`, S13.

## Message and memory model

The intended service model is message-based. Clients discover services through the name service and communicate with task servers using kernel IPC. The source documentation describes page-grant operations for transferring mapped memory between tasks without copying. The receiver controls the granted page mapping; grants are constrained so a sender cannot select arbitrary pages or expose code/stack memory through the documented grant interface.

The security review also identifies ambient task-ID IPC authority and blocking reply behaviour as current issues. These are not minor implementation details: service discovery, endpoint authority, reply semantics and resource limits are core security boundaries.

Name registration itself is now a capability rather than ambient authority: the kernel refuses to deliver a registration whose claimed name is not the sender's own program name, the name service never gives an already-taken name to a different task, and it releases a name when its owner dies so a restarted server can take it back. See `SECURITY.md`, S4.

## Intended multi-personality layout

The longer-term architecture discussed in the development record is conceptually:

- **Native SAND layer:** kernel mechanisms, service discovery, memory/process services, VFS, console, drivers and native APIs.
- **Linux personality:** Linux ELF loading and a Linux syscall server that translates Linux requests into native SAND service operations.
- **Darwin personality:** Mach-style ports/messages, a Mach-O loader, a Darwin/BSD syscall service and the runtime pieces required by selected Darwin applications.
- **Windows application path:** Wine above the Linux personality; Proton only after graphics, driver, input, threading and runtime facilities exist.

This is a design direction. The current implementation has the native foundation and Linux syscall server; it does not include a Darwin personality, a Windows NT personality, Wine or Proton.

## Architecture rules for future work

1. Keep mechanism/policy boundaries explicit.
2. Keep service interfaces versioned and documented.
3. Use capabilities or similarly explicit authority for IPC, device access, memory grants and service registration.
4. Make server failure, client failure and resource exhaustion part of the IPC/VFS/process design.
5. Do not make compatibility-specific assumptions part of the native kernel unless they are genuinely architecture-level mechanisms.
6. Keep an implemented-versus-planned matrix in `docs/STATUS.md` current.
