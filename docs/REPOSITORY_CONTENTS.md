# Repository contents

This repository is a source checkout of SAND, not a documentation bundle. It contains the full
implementation, the build system and the project documentation.

## Top level

| Path | Role |
|---|---|
| `README.md` | Project identity, scope, current limitations and documentation map. |
| `PLAN.md` | Prioritised development roadmap and completion criteria. |
| `AGENTS.md` | Instructions for coding agents and contributors. |
| `SECURITY.md` | Security self-review, confirmed issues and code-review findings. |
| `LICENSE_STATUS.md` | Licensing state of the project. |
| `LICENSE` | GNU GPL v3 text; see `LICENSE_STATUS.md` for its provenance status. |
| `docs/` | Supporting documentation; the map is in `README.md`. |
| `src/` | The implementation and build system (the project root for builds). |

## Implementation and build inputs

Everything under `src/` is a build input. `src/Makefile` builds `src/out/kernel.elf` and
`src/out/initrd.tar`, and the `run`, `run-shell` and `run-efi` targets boot them under QEMU.

| Path | Role |
|---|---|
| `src/kernel.c` | The microkernel: traps, address spaces, scheduler, IPC, ELF loader, initrd reader. |
| `src/boot.asm` | Multiboot v1 entry, GDT/IDT setup and trap frame handling. |
| `src/abi.h` | Kernel/userspace ABI: syscall numbers, message types, address-space layout. |
| `src/linker.ld` | Kernel linker script. |
| `src/user/` | Userspace servers and programs. |
| `src/user/ulib.h` | Freestanding userspace runtime: syscall wrappers, name service and process-manager client. |
| `src/user/vfsc.h` | VFS client interface shared by the servers. |
| `src/user/user.ld` | Linker script for userspace and Linux test programs. |
| `src/linux-tests/` | Linux-personality test programs. |
| `src/rootfs/` | Files copied into the initrd and served read-only. |
| `src/linux-bin/` | Optional externally built Linux ELF programs, including Toybox. |
| `src/tools/` | Toybox build helper and GRUB configuration. |

## Generated and untracked

- `src/out/` holds every build artifact: object files, `kernel.elf`, `initrd.tar`, the staged root
  filesystem and the UEFI disk image. It is created by `make` and is not tracked; do not commit it.
- `src/linux-bin/toybox` is produced by `src/tools/build-toybox.sh` and is not tracked.

## Not present here

- The 33 conversation images reviewed for `docs/DEVELOPMENT_HISTORY.md`.
  `docs/SCREENSHOT_INDEX.md` records their filenames only; the image files are not included.
- Toybox and other prebuilt Linux ELF programs; build them with `src/tools/build-toybox.sh`.
- Any writable-filesystem payload; the initrd filesystem is read-only.
