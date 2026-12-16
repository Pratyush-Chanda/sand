# A small x86-64 microkernel

A hobby microkernel with a Linux compatibility layer, written from scratch (about 3,500 lines of C and
assembly). It boots under QEMU (BIOS or UEFI), starts its servers from an initrd, and runs real static Linux
programs (musl, Toybox) with `fork`/`execve`/pipes, from an interactive shell on the serial port.

## Quick start
Needs: gcc, make, binutils, nasm, qemu-system-x86_64. Optional: `musl-gcc` (for the Linux test programs),
GRUB's EFI tools, mtools and OVMF (for UEFI).

    make run                          # scripted demo; QEMU exits when it is done
    tools/build-toybox.sh && make     # add Toybox (needs musl-gcc, curl) to the initrd
    make run-shell                    # boots to a prompt on this terminal (Ctrl-A X quits QEMU)
    make run-efi                      # the same kernel via UEFI; add KERNEL_ARGS=interactive for the shell
    make check-ns                     # boot the demo and check the name service test's verdict
    make check-elf                    # boot the demo and check the ELF loader test's verdict
    make check-esc                    # boot the demo and check that no control character reaches the serial port

Fedora/Nobara: `sudo dnf install gcc make binutils nasm qemu-system-x86 musl-gcc grub2-tools-extra
grub2-efi-x64-modules mtools edk2-ovmf`. Debian/Ubuntu: `gcc make binutils nasm qemu-system-x86 musl-tools
grub-efi-amd64-bin mtools ovmf`.

In the shell, any command runs as a Toybox applet (`ls /`, `cat /etc/motd`, `wc`, ...); lines with pipes, redirects,
`;`, `&&`, `$x` and so on are run by Toybox's own shell (`ls / | wc -l`), and `sh` starts that shell interactively.
`linux hello-musl` runs a program from /linux, `native fsdemo` one from /bin, `halt` powers off. Output goes to the serial port; there is
no screen output yet.

## How it is put together
The kernel only does address spaces, preemptive scheduling (a 100 Hz timer, 30 ms slices), a clock, synchronous message passing (with page grants), interrupts and
a few privileged calls. Everything else is a task:

| Task | Job |
|------|-----|
| `init` (id 0) | starts the core servers; then runs the name service |
| `console` | serial driver: output, keyboard line editing, interrupts |
| `vfs` | read-only filesystem served from the initrd (a tar file) |
| `procmgr` | loads programs from the VFS and builds their address spaces |
| `linuxsrv` | Linux personality: carries out a Linux program's syscalls (files, memory, ...) |
| `shell` / `launch` | the interactive shell / the scripted demo |

Privileges are capabilities handed out only by `init` (port I/O, initrd access, task building, Linux server).

## Files
`kernel.c`, `boot.asm`, `linker.ld`: kernel. `abi.h`: syscall and message numbers. `user/`: servers and
programs. `linux-tests/`: Linux test programs. `rootfs/`: files that appear in `/`. `tools/`: Toybox build and
GRUB config. `docs/linux-syscalls.md`: Linux syscall status. `SECURITY.md`: known weaknesses (not fixed yet).

## Not done yet
Signal handlers (so Ctrl-C does not interrupt a running program) and threads, a writable filesystem, a screen, networking,
a Mach/XNU personality, and everything in SECURITY.md.
