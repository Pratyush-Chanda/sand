# Contents of the documentation-only archive

This ZIP is intentionally a documentation bundle, not a source-code handoff.

## Included

- Root project documentation: `README.md`, `PLAN.md`, `AGENTS.md`, `SECURITY.md` and `LICENSE_STATUS.md`.
- Architecture, status, build/test, compatibility, technical-decision, development-history and repository-map documents under `docs/`.
- The Linux syscall reference transcribed from the supplied source archive.
- Project overview and a repository map of the separate source archive.
- Source-exclusion hashes and the screenshot filename index; neither source files nor screenshot images are embedded.
- Snapshot provenance and this archive-content description.

## Excluded

- All C, assembly and header source files.
- Makefiles, linker scripts, GRUB configuration and shell scripts.
- Binaries, object files, disk images and generated initrds.
- Root filesystem payload files and Toybox binaries.
- The 33 screenshots from the supplied conversation archive.
- The original `microkernel.tar.gz` and screenshot ZIP themselves.

Every file stored inside this ZIP has the `.md` extension. The source and screenshot archives remain separate user-provided inputs.

## Intended use

Use this bundle as project documentation, onboarding material and context for a coding agent. Use the original `microkernel.tar.gz` for implementation, builds and tests. The documentation does not contain enough information to reconstruct the implementation source code.
