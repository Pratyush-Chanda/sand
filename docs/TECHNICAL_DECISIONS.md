# Technical decisions and recorded preferences

This file summarises choices discussed in the conversation screenshots. It records project direction, not proof that every idea has been implemented.

## 1. Build an OS, not a Linux distribution

The project owner explicitly clarified that the goal is an OS, not a distro. The kernel and core system services are being written as the project's own components. Existing software such as musl and Toybox may be used as userland components, but the OS is not intended to be a repackaged Linux kernel/distribution.

The phrase **SAND — Sand Ain't No Distro** expresses that distinction.

## 2. Keep the microkernel native; put personalities in userspace

The discussion settled on keeping the native microkernel and adding compatibility personalities as userspace servers. Linux, Darwin and Windows interfaces should not be mixed into the kernel simply because they are foreign application interfaces.

## 3. Linux-first sequence

The selected order was to make the native kernel useful, then implement Linux ELF/syscall support as the first compatibility target. A static musl program and Toybox were chosen as practical early workloads because they exercise file descriptors, memory, process operations and shell utilities without first requiring a dynamic linker.

## 4. Wine over the Linux personality

For Windows applications, the preferred direction was Wine on top of the Linux personality rather than immediately implementing an NT kernel personality. The conversation treated Proton as still later because of its additional graphics and runtime requirements.

## 5. Darwin compatibility rather than porting XNU

The XNU discussion distinguished Apple's kernel from the userland interfaces Darwin applications expect. The chosen direction was a Darwin-compatible userspace personality above SAND: Mach-style ports/IPC, Mach-O loading, a BSD syscall service and loader/runtime support. This is a future goal.

## 6. Reuse components where appropriate

The discussion considered reusing components from Darling for the Darwin layer rather than reimplementing every Apple userspace library. This is an investigation direction; any reuse requires dependency and license review. Similar reuse is expected for Wine rather than implementing Windows APIs from scratch.

## 7. musl and Toybox for the first Linux userspace

The project discussion selected musl as the libc for static Linux test programs and Toybox as the command suite. Toybox was preferred over BusyBox in that discussion because of its BSD-style licensing and fit with the project's stated preference to avoid making the OS a GNU userland. The source build helper nevertheless uses GCC/binutils/Make as host build tools; that does not make the OS a GNU distribution.

## 8. Build and validate under QEMU before real hardware

The conversation used QEMU for BIOS and UEFI testing. The screenshots explicitly identify missing hardware capabilities such as a real display path, keyboard/input drivers and broader hardware support. Bare-metal or USB testing should wait until the project has a safe, deliberate hardware plan.

## 9. Grow in dependency order

The recorded roadmap prioritises address spaces, task spawning, ELF loading, VFS and process infrastructure before large compatibility layers. The next native milestones are writable storage, stronger Linux process/terminal semantics, kernel/server hardening, and broader ABI support. Graphics/desktop work is not a prerequisite for the first command-line Linux personality, but it is necessary for later GUI ambitions.
