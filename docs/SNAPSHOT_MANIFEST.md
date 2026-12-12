# Snapshot manifest and provenance

Documentation bundle assembled on 12 December 2026 from the two user-supplied archives listed below.

| Input archive | SHA-256 | Included in this ZIP? |
|---|---|---|
| `microkernel.tar.gz` | `9d52b2692e8eb42f4b534576e2c11976924d11fdc54715f2fc780de647734dc8` | No; referenced as the separate implementation source. |
| `chat screenshots of claude so far.zip` | `a18bc4002aa12c1bcab04abf270122206aab4528824aba848ef34f1e88fcd096` | No; reviewed as historical context, but screenshots are not embedded. |

## Documentation basis

- The source archive's README, Makefile, security notes, Linux syscall notes, build helper, linker/build layout and file inventory were inspected.
- The 33 timestamp-named screenshots were reviewed in filename order to reconstruct the development direction and reported milestones.
- `README.md`, `PLAN.md`, `AGENTS.md` and the supporting project documents were authored as a consolidated Markdown documentation set.
- `SECURITY.md` and `docs/linux-syscalls.md` are based on the documents from the source archive. The security document's introductory status wording was clarified to reflect S6 being marked fixed in the same document.

## Verification boundary

The ZIP is validated as a Markdown-only archive and its CRC integrity is tested. This is packaging validation only. No project build or QEMU test is claimed by creating this archive.
