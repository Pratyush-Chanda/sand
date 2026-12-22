# Instructions for coding agents and contributors

SAND is a from-scratch x86-64 microkernel OS. Treat the source tree and project documentation as the authority for the current implementation. Do not silently replace the architecture with a Linux distribution, a monolithic-kernel design or a simulation of the planned compatibility environments.

## Read first

1. `README.md` — project identity, scope and current limitations.
2. `PLAN.md` — priorities and long-term goals.
3. `docs/ARCHITECTURE.md` — kernel/userspace boundaries.
4. `SECURITY.md` — known security issues and their status.
5. `docs/linux-syscalls.md` — current Linux ABI behaviour and documented tests.
6. `docs/STATUS.md` and `docs/BUILD_NOTES.md` — implementation baseline and build requirements.
7. `docs/TECHNICAL_DECISIONS.md` — choices and rationale already discussed.

## Repository layout

This repository is the source checkout. The implementation lives in `src/`, which is the project root for builds (`cd src && make`). `src/out/` holds generated artifacts and is not tracked; do not commit it.

The project README, the security notes and the Linux syscall notes sit alongside the code in `src/README.md`, `src/SECURITY.md` and `src/docs/linux-syscalls.md`. The maintained copies of the latter two are the top-level `SECURITY.md` and `docs/linux-syscalls.md`; prefer those when the two differ.

Do not invent missing source files based on documentation; inspect the source tree before making implementation changes.

## Architectural constraints

- Preserve the distinction between kernel mechanisms and userspace policy/services.
- Keep filesystem, process management, console, name service and compatibility personalities in userspace unless an explicit design decision justifies moving a mechanism into the kernel.
- Treat IPC, task creation, service registration, memory grants, address-space manipulation and hardware I/O as security boundaries.
- Prefer explicit capabilities and least authority over ambient task IDs or unrestricted privileges.
- Keep Linux-specific behaviour in the Linux personality/server. Do not turn Linux ABI quirks into native kernel policy.
- Treat Darwin/XNU compatibility as a userspace compatibility effort: Mach-style interfaces, Mach-O loading and BSD interfaces above the native microkernel. Do not describe the project as running the XNU kernel.
- Keep Wine above the Linux personality in the planned Windows path. Proton is a later goal, not a current capability.
- Preserve existing ABI structures, syscall numbers, service names, task assumptions and linker layout unless an intentional migration is documented and tested.

## Change discipline

- Make small, reviewable changes with a clear reason.
- Avoid unrelated refactors during bug fixes.
- Update `docs/linux-syscalls.md` whenever Linux syscall behaviour changes. Mark full, partial, placeholder, no-op and unsupported behaviour precisely.
- Update `SECURITY.md` when an issue is fixed, changed or newly discovered. Never mark an issue fixed solely because code was edited; include regression evidence.
- Add tests for success paths, malformed inputs, permissions, resource exhaustion, client/server failure and concurrency/scheduling behaviour where applicable.
- Preserve the current source paths and Makefile build flow unless the build metadata and documentation are updated together.
- Do not commit generated `out/` files, fetched Toybox binaries or unrelated host build products.
- Do not change the Toybox upstream revision silently. The current helper fetches `master`; pin a commit deliberately and document it.

## Verification expectations

After inspecting the source checkout and confirming the toolchain:

1. Run the narrowest test relevant to the change.
2. Run a clean build.
3. Run the relevant BIOS/QEMU boot and, where appropriate, the UEFI/QEMU path.
4. Run existing native and Linux compatibility tests affected by the change.
5. Record tool versions, commands, results and environmental blockers.

The source Makefile provides `make`, `make run`, `make run-shell`, `make run-efi KERNEL_ARGS=interactive` and `make clean`. UEFI builds require additional GRUB EFI tools/modules, mtools and OVMF. musl-linked test programs require `musl-gcc`.
`make check-static` runs the static checks only (no QEMU, no userspace run): `check-syscall-nrs` validates the Linux syscall dispatch table in `user/linuxsrv.c` against the host x86-64 ABI header.

Never report a test as passed if it was not run. Clearly label code inspection, historical test evidence and tests performed in the current environment as different kinds of evidence.

## Licensing and dependencies

- No project license was present in the project source tree. Do not add one or claim particular reuse rights without the project owner's decision.
- Review and retain third-party license notices when adding or distributing dependencies.
- Do not vendor large dependencies without a clear reason.
- The planned use of musl, Toybox, Darling, Wine or Proton does not automatically grant permission to redistribute every component or binary; assess each dependency independently.

## Reporting format

When summarising work, separate:

- confirmed implementation;
- code-inspection findings;
- tests actually run and their results;
- historical results from existing docs/screenshots;
- remaining limitations and recommendations.

Avoid describing planned compatibility as implemented compatibility.
