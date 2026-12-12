# Original source repository map

This map describes the contents of the separately supplied `microkernel.tar.gz`. The source archive has a top-level `mk/` directory. None of the files listed below are included in the Markdown-only documentation ZIP unless their names end in `.md` and a documentation copy is explicitly present there.

| Original path | Role |
|---|---|
| `mk/README.md` | Original project overview and build notes. |
| `mk/Makefile` | Kernel, userspace, Linux test, initrd and QEMU build targets. |
| `mk/kernel.c` | Kernel implementation. |
| `mk/boot.asm` | Multiboot/boot entry assembly. |
| `mk/abi.h` | Kernel/userspace ABI, syscall and message definitions. |
| `mk/linker.ld` | Kernel linker layout. |
| `mk/user/user.ld` | Userspace and Linux test ELF linker layout. |
| `mk/user/` | Native userspace programs and servers, including init, console, VFS, process manager, Linux syscall server, shell and support code. |
| `mk/user/ulib.h` | Userspace support library interface/implementation header. |
| `mk/user/vfsc.h` | VFS client interface. |
| `mk/linux-tests/` | Small Linux-personality test programs. |
| `mk/rootfs/` | Files copied into the initrd filesystem. |
| `mk/linux-bin/` | Optional externally built Linux ELF programs, including Toybox when generated. |
| `mk/tools/build-toybox.sh` | Downloads and builds static musl-linked Toybox. |
| `mk/tools/grub.cfg` | GRUB configuration used by the UEFI image build. |
| `mk/SECURITY.md` | Security self-review and outstanding issues. |
| `mk/docs/linux-syscalls.md` | Linux syscall support and verification notes. |

## Build-critical relationship

The Makefile depends on the C translation units, headers, boot assembly, linker scripts, GRUB config, root filesystem and optional Linux binaries. A documentation-only bundle cannot replace any of those inputs. The original source archive must be extracted intact before building.

## Source archive inventory

The supplied tarball contains the kernel implementation, native userspace program sources, C-based Linux test programs, headers, assembly/linker inputs, build tooling, root filesystem data and the two original Markdown documents (`mk/README.md`, `mk/SECURITY.md`, plus `mk/docs/linux-syscalls.md`). Use the actual tar listing as the definitive inventory if the source archive changes.
