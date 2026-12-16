# Technical decisions and recorded preferences

This file summarises choices discussed in the conversation screenshots, plus implementation decisions made later in the repository. It records project direction, not proof that every idea has been implemented.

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

## 10. Name registration is a capability, not ambient authority

When S4 (name spoofing) was fixed, the decision was to split the problem into a kernel mechanism and a userspace policy, matching the rest of the architecture.

The kernel holds only identity: a message that asks the name service to register a name may only carry the name the sending task's program was given at creation. The check happens in the send path, before the message is queued, so a forged claim is refused immediately instead of blocking a sender (which would have fed the S1 problem). The name is compared as its 16-byte packed form, the same form `pack_name()` produces, so a claim is exactly the packed program name and nothing else.

The policy stays in the name service (`init`, in userspace): `init` binds the core service names to the servers it starts, so `console`, `vfs`, `procmgr` and `linux` can never be claimed by another task, and a name that is already taken is never given away. `init` also keeps the alias case (`linuxsrv` serves the name `linux`) as policy rather than bending the kernel rule.

`init` watches for task deaths and releases the names of owners that die. Without this, the no-overwrite rule would have been a regression of its own: a server that restarts could never take its name back, and a dead owner would keep answering lookups with an id whose slot the kernel may later hand to an unrelated task. The kernel only recycles a slot once every watcher has seen the death, and `init` is a watcher, so a released name can never end up pointing at a different task that reused the slot. This also means a dead slot now waits on `init` reading its death notice, which is the S2 mechanism applied to one more task: `init` reads deaths continuously, but a name service that is itself stuck (S1) would hold slots as well. The remaining weakness is that a client may still hold an id it looked up before the owner died; that is the bare-task-id problem of S10, not a name-registration problem.

Two consequences were accepted deliberately: the capability is the program name, so two instances of the same program are indistinguishable to the kernel (today the code behind a name is the same binary from the read-only initrd, so this is instance selection, not impersonation — a writable filesystem would need `procmgr` to grant names explicitly); and names are still bare task ids, so stale ids remain a problem under S10. A consequence of the same kind: a name that no core service owns is first-come-first-served between two instances of the same program, because `procmgr` lets any client start any program in `/bin`.

## 11. An image is bounded before it is mapped, not by whatever fails later

When S13 was fixed, the decision was to make the loaders state the bounds they enforce instead of letting a later allocation failure stand in for them.

`procmgr` is the reachable loader: it reads a program file through the VFS, so a client can ask it to load an image the client picks (any file in the read-only initrd). Its segment test used to add `vaddr + memsz` and compare the sum with the end of the code window. `memsz` was already bounded, but `vaddr` was not, so a `vaddr` near 2^64 made the sum wrap round and the segment passed the check; the loader then mapped it outside the code window, in the kernel's high half, and started the program. A segment that was merely too big was only stopped by the scratch `mmap` failing, which reports a memory error rather than a bad image.

The rule is now stated as the bounds themselves: a segment must start inside the code window (`vaddr` in `[CODE_BASE, CODE_END)`) and must fit in what is left of it (`memsz <= CODE_END - vaddr` — a subtraction, so it cannot wrap). An image may not exceed 16 MiB and a segment may not exceed 1 MiB, which is what one `sys_task_map` call can map anyway (`MAX_GRANT_PAGES` pages), so the size limit does not narrow what could be loaded before; it only says so up front instead of after the memory for the segment has been taken and handed back. The kernel's own loader (used for the initrd programs `init` starts) got the same shape, and the kernel's `SYS_TASK_MAP` range check was changed from `dst + n * 4096` to a subtraction for the same reason: it was the last line of defence and it had the same wrap.

Two consequences were accepted deliberately: an image that used to be refused with `ENOMEM` is now refused with `ENOEXEC`, so the reason a load fails is the image and not the allocator (this is visible in the Linux personality's `execve` error); and the high-half page tables the wrap used to create are no longer created, which also removes a small frame leak in the task teardown path (the teardown frees the tables under a task's first PML4 entry only).

The regression test is the `elf-test` program, which loads two broken images built by `tools/mkbadelf.c` (one oversized segment, one segment whose `vaddr` wraps the sum) and requires both to be refused, while a good program still loads; `make check-elf` runs it.

## 12. Output that reaches the operator's terminal is filtered

When S14 was fixed, the decision was to filter on the way to the terminal and to the log, not to sanitise the data at the source.

Two paths carry user bytes to the serial port: the short inline form (`MSG_PRINT`, 16 bytes in the message) and the shared-page form (`MSG_PRINT_PAGE`, up to 4096 bytes). Both are now printed through one filter in the console server. A control character is replaced by `?`, one output byte per input byte, so the cursor does not drift and the length of the text is not changed. Well-formed UTF-8 is kept as it is, with one exception: the two-byte form of the C1 controls (`C2 80`..`C2 9F`, that is `U+0080`..`U+009F`) is replaced as well, because a terminal in UTF-8 mode acts on `U+009B` as a control. A byte that is not part of a well-formed sequence is replaced, so a stray `0x9B` cannot reach the terminal either. The filter holds a lead byte until its sequence is complete, so a character split across two messages survives; the console's own text is not filtered, but a half-held sequence is let go before it, so the console's words do not end up behind it.

The kernel logs task names, and a task name is data: it is the name a client asked `procmgr` for, and it ends up in the log when the task starts, is refused, dies or misbehaves. The kernel now filters names and paths when it prints them, and prints anything that is not printable ASCII as `?`. The stored name is deliberately left as it is: it is also the identity a task claims its service name with (the kernel compares the packed claim with the sender's own program name), so rewriting it would change what a task is allowed to register. Filtering at print time keeps the identity exact and only makes the log safe to read.

The console filter covers Linux programs as well: the Linux server sends their output to the console as a shared page, so `write` from a Linux program is filtered on the same path.

The regression test is the `esc-test` program, which sends an escape sequence inline, an escape sequence, a bell and a stray C1 byte in a shared page, and asks `procmgr` for a program whose name carries an escape byte (the build stages a copy of `client-a` under such a name). The console cannot be read back, so `make check-esc` makes the assertions on the captured serial log: the filtered forms have to be there, the UTF-8 text has to be unchanged, and not a single control byte may be left in the log.
