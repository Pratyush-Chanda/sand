# Snapshot manifest and provenance

## Inputs recorded in this repository

This manifest records what the current checkout contains and how each part can be identified. Every
input listed here is a file in this repository; there are no external archives, bundles or fetched
packages to resolve before working in this tree.

| Input | Location | How it is identified |
|---|---|---|
| Project source tree | `src/` | Per-file sizes and SHA-256 hashes in `docs/SOURCE_INVENTORY.md`; the tracked file list is `git ls-files src`. |
| Project documentation | `README.md`, `PLAN.md`, `AGENTS.md`, `SECURITY.md`, `LICENSE_STATUS.md`, `docs/` | Tracked by git; see `git ls-files`. |
| Build system | `src/Makefile` | Builds `src/out/kernel.elf` and `src/out/initrd.tar`; the `run`, `run-shell` and `run-efi` targets boot them under QEMU. |
| Conversation images | Not included | 33 images were reviewed while reconstructing the project history; their filenames are listed in `docs/SCREENSHOT_INDEX.md`. The image files are not part of this repository. |

## This checkout

| Item | Value |
|---|---|
| Git revision | `6e2af15` (`initial release`) |
| Source tree | `src/` — the project root for builds; per-file hashes in `docs/SOURCE_INVENTORY.md`. |
| Documentation set | `README.md`, `PLAN.md`, `AGENTS.md`, `SECURITY.md`, `LICENSE_STATUS.md` and `docs/`. |
| Generated artifacts | `src/out/` — present in the working tree but untracked; not part of the source. |

## Documentation basis

- The project README, Makefile, security notes, Linux syscall notes, build helper, linker and
  build layout, and file inventory were inspected in `src/`.
- The 33 timestamp-named conversation images were reviewed in filename order to reconstruct the
  development direction and the reported milestones.
- `SECURITY.md` and `docs/linux-syscalls.md` are based on the project documents under `src/`. The
  security document's introductory wording was clarified to reflect S6 being marked fixed in the
  same document.
- `docs/REPOSITORY_MAP.md` describes the source paths and their responsibilities.

## Verification boundary

Recording these fingerprints is provenance only. It is not a claim that the project was built or
booted under QEMU in this environment; see `docs/STATUS.md` for the distinction between
source-present, documented, historical and current-verification evidence.
