# Repository map

This map describes the source tree in this repository. The project root for builds is `src/`.

| Path | Role |
|---|---|
| `src/README.md` | Original project overview and build notes. |
| `src/Makefile` | Kernel, userspace, Linux test, initrd and QEMU build targets. |
| `src/kernel.c` | Kernel implementation. |
| `src/boot.asm` | Multiboot/boot entry assembly. |
| `src/abi.h` | Kernel/userspace ABI, syscall and message definitions. |
| `src/linker.ld` | Kernel linker layout. |
| `src/user/user.ld` | Userspace and Linux test ELF linker layout. |
| `src/user/` | Native userspace programs and servers, including init, console, VFS, process manager, Linux syscall server, shell and support code. |
| `src/user/ulib.h` | Userspace support library interface/implementation header. |
| `src/user/vfsc.h` | VFS client interface. |
| `src/linux-tests/` | Small Linux-personality test programs. |
| `src/rootfs/` | Files copied into the initrd filesystem. |
| `src/linux-bin/` | Optional externally built Linux ELF programs, including Toybox when generated. |
| `src/tools/build-toybox.sh` | Downloads and builds static musl-linked Toybox. |
| `src/tools/grub.cfg` | GRUB configuration used by the UEFI image build. |
| `src/SECURITY.md` | Security self-review and outstanding issues, alongside the code. |
| `src/docs/linux-syscalls.md` | Linux syscall support and verification notes. |

## Build-critical relationship

The Makefile depends on the C translation units, headers, boot assembly, linker scripts, GRUB config,
root filesystem and optional Linux binaries. All of them are present in this checkout, so the tree can
be built as it stands; see `docs/SOURCE_INVENTORY.md` for per-file hashes.

## Inventory

The tree contains the kernel implementation, native userspace program sources, C-based Linux test
programs, headers, assembly/linker inputs, build tooling, root filesystem data and the Markdown
documents that live alongside the code (`src/README.md`, `src/SECURITY.md`,
`src/docs/linux-syscalls.md`). The tracked file list is the definitive inventory;
`git ls-files src` prints it.
