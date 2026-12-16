# Verification record

What was actually run against this checkout, with the tools and the commands, so that a later
run can be compared with it. Historical results quoted elsewhere in the project documentation
are a different kind of evidence; the categories are listed in `docs/STATUS.md`.

## 2026-12-16 — Phase 0 baseline

**Revision.** `5adfbb8` ("fix: bound ELF segments before they are mapped") plus an uncommitted
working tree: the S14 output filter (console filter, kernel name filter, `esc-test`) and the
Phase 0 tooling (the inventory checker, the pinned Toybox revision). The tree is not clean, so
the inventory hashes in `docs/SOURCE_INVENTORY.md` describe the working tree, not the commit.

**Host.** Nobara 44 (Fedora 44 base), Linux 7.3.8-201.eac.nobara.fc44.x86_64, x86-64.

**Tools.** gcc 16.2.1 (Red Hat 16.2.1-3); NASM 3.02; GNU ld 2.46.1-1.fc44; GNU Make 4.4.1;
QEMU 10.2.2 (qemu-10.2.2-1.fc44); musl-gcc = gcc 16.2.1; grub2-tools-extra 2.12-68.fc44
(grub2-mkstandalone); mtools 4.0.50-1.fc44; edk2-ovmf 20260812-10.fc44
(`/usr/share/OVMF/OVMF_CODE.fd`, `/usr/share/OVMF/OVMF_VARS.fd`).

**Toybox.** Built from the pinned upstream revision `6a0c0ef5eeb2c43e4feef9781398c1718b8bddcb`
with `src/tools/build-toybox.sh`; the binary is 875144 bytes and is not committed
(`src/linux-bin/` is ignored).

### Commands and results

| Command | Result |
|---|---|
| `sh src/tools/check-inventory.sh` | 38 of 38 source files match the recorded size and SHA-256; no file under `src/` is unlisted |
| `cd src && make clean && make` | clean build; the only warning is the pre-existing `ld` warning about an RWX LOAD segment |
| `cd src && make check-ns` | PASS — 27 name service checks |
| `cd src && make check-elf` | PASS — 3 ELF loader checks |
| `cd src && make check-esc` | PASS — 3 output filter checks |
| `cd src && make run-efi` (UEFI/OVMF) | boots to the same three verdicts; `frames leaked: 0`; 0 control bytes in the guest's serial output |
| `cd src && make run-shell`, then `native esc-test` | passes in the interactive shell; prompt, echo and line editing unaffected |
| `cd src && make run` (scripted demo) | `proc-test` 23 of 23 (fork/exit status, memory isolation, pipes, `EPIPE`, `execve` and its error paths, `kill`, `ECHILD`, `ESRCH`, 40 fork/wait cycles, `nanosleep` timing, clock agreement, a spinning child not blocking its parent, three parallel sleepers); 13 Toybox commands (echo, uname, pwd, ls, ls -l, cat, wc, head, stat, `sh -c 'ls / \| wc -l'`, cat of a missing file, mkdir on the read-only filesystem); `frames leaked: 0` |

### Negative controls

The S13 and S14 fixes were checked against builds with the fix reverted, so that the tests are
known to discriminate: the S13 program fails 2 of its 3 checks without the segment bounds, and
the S14 program fails its check and leaves 5 control bytes in the serial log without the
filters. The details are in the `SECURITY.md` entries for S13 and S14.

### Not re-run here

- The 62-command Toybox file check and the wider Toybox-shell matrix in the "Verified" section
  of `docs/linux-syscalls.md` are interactive-session checks and are not part of the scripted
  demo, so they were not repeated here.
- The Darwin/Darwin-compatibility and Windows/Wine items in `PLAN.md` are research directions
  and have no implementation to test.

### Notes and blockers

- The UEFI path prints GRUB's own terminal escape sequences before the kernel starts. Those
  come from the bootloader, not from this system; the guest's own serial output after the
  handover is free of control bytes.
- `src/out/` (generated build output) and `src/linux-bin/` (the fetched Toybox binary) are now
  listed in `.gitignore`, so they cannot be committed by accident.
