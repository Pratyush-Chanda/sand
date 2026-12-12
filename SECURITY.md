# Known security issues

This is the project's security self-review, not a formal audit. S6 is marked fixed in this snapshot; the remaining entries are open findings or review items.
Status: **confirmed** = reproduced with a test program in QEMU; **review** = found by reading
the code, not yet reproduced. The review may be incomplete.

| ID | Severity | Status | Issue | Planned fix |
|----|----------|--------|-------|-------------|
| S1 | High | confirmed | **Servers freeze on a hostile client.** `init` (name service), `vfs` and `procmgr` reply with a blocking send. A client that sends a request and never receives the reply leaves the server stuck in send, and every other client then hangs. Tested: the name service froze for everyone. | A reply primitive that never blocks (L4-style reply capability / send-only-if-receiving), plus IPC timeouts (the timer now exists). |
| S2 | Medium | confirmed | **Any task can pin task slots.** `SYS_WATCH` is open to everyone, and a dead task's slot is only freed once every watcher has read its death notice. A watcher that never reads exhausts the 16 slots (tested: only 10 of 30 spawns succeeded). | Make watch a capability, and use task-id generation numbers so slots never wait on watchers. |
| S3 | Medium | confirmed | **One client can exhaust the VFS handle table.** The 64 handles are global. Tested: after one client opened 70 files, everyone else got `-12`. Linux programs draw on the same 64 (the Linux server opens one per open descriptor, up to 32 per program). | Per-client handle quotas. |
| S4 | High | review | **Name spoofing.** Anyone can register or overwrite any name, so a task can impersonate `console`, `vfs` or `procmgr`. | Only let init register the core names (policy table or capability bound at spawn); no overwrite. |
| S5 | High | review | **Console has IOPL=3.** It can use all 65536 I/O ports, not just the serial port, so an exploited console can program any device and DMA into the kernel. | TSS I/O permission bitmap limited to 0x3F8-0x3FF; IOMMU later. |
| S6 | High | **fixed** | **No preemption.** (Fixed: a 100 Hz timer now preempts user programs every 30 ms. Tested with a child that spins forever: the parent keeps sleeping, waking and can kill it.) User code used to run with interrupts off and there was no timer, so a task that looped forever hung the whole machine. | Done. Timer: PIT; scheduler: round robin. |
| S7 | Medium | review | **Unlimited task creation and memory use.** Any client can ask `procmgr` for tasks until the slots or the 32 MiB frame pool run out. Quotas are per task only. | Per-requester limits, ownership and accounting in `procmgr`. |
| S8 | Medium | review | **Hardening is off.** No NX (data and stack pages are executable), no SMEP/SMAP, CR0.WP not set, no ASLR. | Enable EFER.NXE with NX bits, CR4.SMEP/SMAP, CR0.WP; ASLR in the loaders. |
| S9 | Medium | review | **Meltdown/Spectre.** The kernel and all RAM are mapped (supervisor-only) in every address space, with no KPTI and no speculation mitigations. | KPTI and the usual mitigations. |
| S10 | Medium | review | **IPC has ambient authority.** Any task can send to any task id, and ids are small integers that get reused, so a stale id can reach the wrong service. | Endpoint capabilities with generation counts. |
| S11 | Medium | review | **No IPC timeouts.** A blocked send or receive waits forever, so a hung server hangs its clients (related to S1). | Timeouts: `SYS_TIMER_SET` now exists, so a receive-with-timeout can be built on it. |
| S12 | Low | review | **Unauthenticated boot chain.** Kernel and initrd are unsigned. Whoever can change the image controls `init`, which holds the most privilege. | Signed images and Secure Boot / measured boot. |
| S13 | Low | review | **`procmgr` ELF check relies on `mmap` to reject oversized segments.** It adds `vaddr + memsz` without bounding `memsz` first. The kernel's loader does check it. | Explicit bound. |
| S14 | Low | review | **Unsanitised output.** The console writes raw user bytes to serial (terminal escape injection) and the kernel logs task names as given. | Filter control characters. |
| S15 | Low | review | **Single kernel stack, no IST for double fault.** A kernel bug becomes a reset instead of a clean panic. Not user-triggerable today. | IST stacks for fault vectors. |

| S16 | Low | review | **Linux `mprotect` is a no-op.** Pages keep the protection they were mapped with (read-only or read-write), so `PROT_NONE` guards and later permission changes are not enforced. Together with S8 (no NX) this weakens Linux programs' own defences. | Real `mprotect` through a kernel call; NX. |
| S17 | Medium | review | **`AT_RANDOM` is a fixed placeholder**, not random, so stack-protector canaries and any libc randomisation are predictable. `getrandom` is not implemented either. | Kernel entropy source (RDRAND/RDSEED plus timing), used for `AT_RANDOM` and `getrandom`. |
| S18 | Low | review | **The Linux server handles one syscall at a time.** A client stuck behind something slow delays every Linux client (same family as S1); in particular a program waiting for keyboard input holds up all other Linux programs until a line is typed. Waiting on pipes and `wait4` do not block it. | Per-client handler threads, or non-blocking server design. |

| S19 | Low | review | **The serial shell is unauthenticated and runs as root-equivalent.** Anyone with access to the serial port (or the QEMU terminal) can run anything.  | Login/authentication before any real-hardware use. |

| S20 | Low | review | **Signals have no permission checks.** Every Linux process is uid 0, so any of them can kill any other (`kill`), and there are no handlers: every signal that is not ignored terminates the target. | A uid/permission model; real signal delivery. |
| S21 | Low | review | **`fork` copies all writable memory** (no copy-on-write), and the 16 task slots are shared with the servers: a Linux program that forks in a loop uses up memory and slots (an instance of S7). | Copy-on-write; per-process limits. |

| S22 | Low | review | **Ctrl-C does not interrupt a running program** (there are no signals yet), so a runaway program in the interactive shell can only be stopped by `halt` or by `kill` from another process. | Signal delivery; a foreground process group. |

Already handled: handles are closed when their owner dies; user memory is only read after
page-table checks; grants cannot cover code or stack; read-only grants are enforced; the sender id
on a message is set by the kernel and cannot be forged; frames are zeroed on allocation; a program that loops forever cannot freeze the machine (preemption); the wall clock is read once from the RTC and cannot be set by programs; `execve` swaps in a freshly built image, clears all registers and FPU state, and only the Linux server (which must be the image's creator) can do it; `procmgr` only accepts exec requests from the Linux server; FPU/SSE registers are saved and restored per task (no leaking between tasks); Linux clients can only use `syscall` and native tasks only `int 0x80` (the wrong one kills the task); the Linux server only reads and writes pointers inside the client's own user range and refuses writes into read-only pages (tested with kernel, unmapped, wrapping and read-only pointers).
