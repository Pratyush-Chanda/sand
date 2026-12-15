# Build and test notes

## Where to build

The source checkout is in this repository, under `src/`. Run every build and run command from that directory; the Makefile's paths are relative to it.

The notes below describe that build layout and its dependencies.

## BIOS/QEMU build

The README lists these required tools:

- GCC;
- GNU Make;
- GNU binutils (`ld` and `objcopy`);
- NASM;
- `qemu-system-x86_64`.

The Makefile builds `out/kernel.elf` and `out/initrd.tar`. Its `run` target boots the image through QEMU's Multiboot kernel-loading support. `run-shell` passes the `interactive` kernel argument and attaches the serial monitor to the terminal.

## musl and Linux tests

`musl-gcc` is optional for the musl-linked Linux test programs. When available, the Makefile includes the `hello-musl`, `proc-test` and `spin` Linux test executables in the initrd. `hello-raw` is built without musl.

## Toybox helper

The `tools/build-toybox.sh` helper requires `curl`, `make`, `musl-gcc` and system Linux kernel headers. It downloads a tarball from the Toybox GitHub `master` branch, enables Toybox's shell-related options, builds a static musl-linked Toybox executable for the fixed Linux load address, and copies it to `linux-bin/toybox`.

The script does not pin a commit. Builds made at different dates may therefore use different Toybox revisions. Pin and record a specific revision before depending on reproducible Toybox builds.

## UEFI/QEMU build

The UEFI target additionally requires:

- `grub-mkstandalone` or `grub2-mkstandalone`;
- GRUB x86_64-efi modules;
- `mtools` (`mformat`, `mmd`, `mcopy`);
- OVMF firmware code and variables images;
- `qemu-system-x86_64`.

The Makefile searches common paths for GRUB modules and OVMF files. It exposes `GRUB_MKSTANDALONE`, `GRUB_DIR`, `OVMF_CODE` and `OVMF_VARS` for overrides.

## Build entry points

Run these from the `src/` directory:

| Command | Purpose |
|---|---|
| `make` | Build the kernel ELF and initrd. |
| `make run` | Boot the scripted QEMU path. |
| `make run-shell` | Boot to the interactive serial shell. |
| `make run-efi` | Build and boot the UEFI image under OVMF/QEMU. |
| `make run-efi KERNEL_ARGS=interactive` | UEFI boot to the interactive shell. |
| `make check-ns` | Boot the scripted demo and check the name service test's verdict (`ns-test`); fails if a check fails. |
| `make check-elf` | Boot the scripted demo and check the ELF loader test's verdict (`elf-test`); fails if a check fails. |
| `make clean` | Remove the `out/` build directory. |

## The broken images the ELF test loads

The initrd carries two deliberately malformed ELF images (`bad-big` and `bad-wrap`) so that the
loader test has something to refuse. They are written by `tools/mkbadelf.c`, a small host program
built with the ordinary GCC during `make` and written into the staged `/bin` directory; no broken
binary is kept in the source tree.

## What to record when testing

For each run, record the source revision, host distribution, compiler/assembler/linker versions, QEMU version, firmware path (for UEFI), command line, exit status and relevant serial output. Distinguish a clean build from a boot test, and distinguish BIOS from UEFI results.

Do not treat historical QEMU output in the screenshots or source documentation as evidence that a new checkout or later change still passes.
