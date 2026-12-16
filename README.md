# SAND — Sand Ain't No Distro

**An independent x86-64 operating-system project built around a microkernel.**

SAND is being developed as an operating system in its own right, not as a distribution assembled around an existing Linux or BSD kernel. The project owns its kernel and core system services. Linux, Darwin and Windows support are intended to be compatibility environments layered on top of that native foundation; they are not the definition of the OS itself.

The name is the project's current working identity: **SAND — Sand Ain't No Distro**.

> **Project state:** experimental hobby OS. The implementation boots under QEMU in BIOS and UEFI configurations, runs separate userspace tasks, provides a serial shell, and runs a constrained set of static x86-64 Linux programs through a Linux syscall server. It is not a general-purpose desktop OS and does not yet implement the planned Darwin or Windows environments.

## What exists today

The implementation is a small x86-64 microkernel with per-task address spaces, a frame allocator, synchronous IPC with page grants, preemptive round-robin scheduling, timer and clock support, and a set of native userspace servers. The project README (`src/README.md`) describes the kernel as responsible for core mechanisms while higher-level policy and services run in userspace.

The current userspace includes:

- `init`, which starts the core servers and provides the name service;
- `console`, which handles serial output, line editing and console interrupts;
- `vfs`, which serves a read-only filesystem built from the initrd;
- `procmgr`, which loads native programs and constructs task address spaces;
- `linuxsrv`, which services system calls from Linux-personality programs;
- `shell` and `launch`, for interactive and scripted command execution.

The Linux personality supports a subset of the x86-64 Linux syscall interface. The documented target programs are static, non-PIE ELF binaries linked for the address at which this OS loads them. musl-linked test programs and Toybox are part of the documented workflow.

## Architectural direction

The intended design is one native microkernel hosting multiple independent userspace personalities:

1. **Native SAND services and applications** use the project's own interfaces.
2. **Linux personality** translates Linux system calls into SAND services. This is the current compatibility workstream.
3. **Darwin personality** is a longer-term goal involving Mach-style IPC/ports, Mach-O loading, BSD system interfaces and the runtime requirements around `dyld`. This is not present in the implementation.
4. **Windows application support** is planned as a later path through Wine, initially above the Linux personality. Proton is further downstream and depends on substantial graphics, threading, filesystem, networking and runtime work.

These are separate userspace environments, not kernels embedded inside the kernel. See [Architecture](docs/ARCHITECTURE.md) and [Compatibility direction](docs/COMPATIBILITY_DIRECTION.md).

## Current limitations

The current implementation has a read-only initrd-backed VFS. Linux signal handling is incomplete; `mprotect` is documented as a no-op; shared-address-space threads and futexes are missing; file-backed `mmap`, networking, graphics, hardware keyboard/mouse input and a writable filesystem are not implemented. `SECURITY.md` records further hardening concerns.

The project has been tested in QEMU according to its README, syscall notes and the conversation screenshots. Those recorded results are not a substitute for rerunning the tests against the exact checkout being worked on.

## Documentation map

| File | Purpose |
|---|---|
| [`PLAN.md`](PLAN.md) | Prioritised development roadmap and completion criteria. |
| [`AGENTS.md`](AGENTS.md) | Instructions for AI coding agents and contributors. |
| [`SECURITY.md`](SECURITY.md) | Security self-review, confirmed issues and code-review findings. |
| [`LICENSE_STATUS.md`](LICENSE_STATUS.md) | Licensing state of the project. |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Current kernel/userspace design and intended multi-personality model. |
| [`docs/STATUS.md`](docs/STATUS.md) | Implemented features, limitations and evidence boundaries. |
| [`docs/VERIFICATION.md`](docs/VERIFICATION.md) | Dated records of the builds, boots and tests that were actually run. |
| [`docs/BUILD_NOTES.md`](docs/BUILD_NOTES.md) | Required tools, build targets and dependency notes. |
| [`docs/linux-syscalls.md`](docs/linux-syscalls.md) | Detailed Linux syscall coverage and documented test results. |
| [`docs/COMPATIBILITY_DIRECTION.md`](docs/COMPATIBILITY_DIRECTION.md) | Linux, Darwin and Windows compatibility goals. |
| [`docs/TECHNICAL_DECISIONS.md`](docs/TECHNICAL_DECISIONS.md) | Architectural choices and decisions recorded in the project discussion. |
| [`docs/DEVELOPMENT_HISTORY.md`](docs/DEVELOPMENT_HISTORY.md) | Chronological summary of the conversation screenshots. |
| [`docs/REPOSITORY_MAP.md`](docs/REPOSITORY_MAP.md) | Map of the source tree's paths and responsibilities. |
| [`docs/PROJECT_OVERVIEW.md`](docs/PROJECT_OVERVIEW.md) | Compact project summary for newcomers. |
| [`docs/SOURCE_INVENTORY.md`](docs/SOURCE_INVENTORY.md) | Inventory and hashes of the source files under `src/`. |
| [`docs/SCREENSHOT_INDEX.md`](docs/SCREENSHOT_INDEX.md) | Filenames of the reviewed screenshots; images are not bundled. |
| [`docs/README.original.md`](docs/README.original.md) | Project README as shipped alongside the code, preserved verbatim. |
| [`docs/REPOSITORY_CONTENTS.md`](docs/REPOSITORY_CONTENTS.md) | What this checkout contains, and what it does not. |
| [`docs/SNAPSHOT_MANIFEST.md`](docs/SNAPSHOT_MANIFEST.md) | Provenance and content fingerprints for this checkout. |

## Repository layout

This repository is a source checkout, not a documentation bundle. The implementation lives in `src/`,
which is the project root for builds:

| Path | Contents |
|---|---|
| `src/kernel.c`, `src/boot.asm`, `src/linker.ld`, `src/abi.h` | The microkernel: boot entry, trap handling, address spaces, scheduler, IPC, ELF loader, and the kernel/userspace ABI. |
| `src/user/` | Userspace servers and programs: `init`, `console`, `vfs`, `procmgr`, `linuxsrv`, `shell`, `launch` and demo clients. |
| `src/linux-tests/` | Linux-personality test programs (raw and musl-linked). |
| `src/rootfs/` | Files staged into the initrd and served read-only by the VFS. |
| `src/tools/` | Toybox build helper and the GRUB configuration used by the UEFI image. |
| `src/Makefile` | Build, run and UEFI targets. |
| `src/out/` | Generated build output. Not tracked; never commit it. |

Build and run from `src/`:

    make            # kernel ELF and initrd
    make run        # scripted demo boot under QEMU
    make run-shell  # interactive serial shell
    make run-efi    # UEFI boot (needs GRUB EFI tools, mtools and OVMF)
    make check-ns   # boot the demo and check the name service test's verdict
    make check-elf  # boot the demo and check the ELF loader test's verdict
    make check-esc  # boot the demo and check that no control character reaches the serial port

## License

No project license file was present in the project source tree. Do not infer a license from the use of musl, Toybox, GCC, or other tools. See [`LICENSE_STATUS.md`](LICENSE_STATUS.md).
