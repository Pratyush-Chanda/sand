# Source exclusions and restoration reference

This documentation-only archive intentionally excludes **every non-Markdown file** from the supplied `microkernel.tar.gz` project snapshot. That includes implementation and test source, headers, assembly, linker scripts, the Makefile, GRUB configuration, build scripts and root-filesystem data. No source code or build input is embedded here.

The table records the non-Markdown files present in the original source archive, along with their original byte sizes and SHA-256 hashes. These values are a restoration reference; they do not mean the files are included in this ZIP.

| Original path inside `mk/` | Size (bytes) | SHA-256 |
|---|---:|---|
| `mk/Makefile` | 5985 | `6b680ac1680e2646b82e0f58ec152ed751e40d6c86e9148a23db696c2c104802` |
| `mk/abi.h` | 7208 | `c1e30152ad8ae357651307d51e2d8063312e25fa9ea4710fca23e0d92874dc51` |
| `mk/boot.asm` | 3790 | `9d4c3869b2a4170b0ad30b9b161c1f453e88b5c83b9cf07b05d58de5eaa30b0c` |
| `mk/kernel.c` | 53083 | `506ead5284f92d92247cc3533c31bc0c5154027b974aea1a6b4928ff6bd0ba03` |
| `mk/linker.ld` | 284 | `d15242ac332547e0fe96c85a7d6f393fbb7e16fec32fee865323657f9fa5838c` |
| `mk/linux-tests/hello-musl.c` | 574 | `7fc9eddbfc3998eeae1de1ae21a566bf002ea1ea1d62b0eb3d9b45c8537f27ed` |
| `mk/linux-tests/hello-raw.c` | 1441 | `82b0810d75064845c7665fa192f18bfc205bb3b0df5a2e0842f75b4079f20356` |
| `mk/linux-tests/proc-test.c` | 6674 | `5f160604b8c0e97196dffa75b9f3b6fa3e350e8f538304bd01254a359b7b6ef8` |
| `mk/linux-tests/spin.c` | 143 | `b6d1b1b58b98e622c30f2fa8351678af3643ca9c32693cff2a947f9046684f60` |
| `mk/rootfs/etc/group` | 10 | `7a696fcfba89a55a6d73fa1a03c7f071fad2141340027b17a25db249e26b9be8` |
| `mk/rootfs/etc/motd` | 116 | `83398a172bdbcbd9e8326aa653be50510d6c49e3d38fb9362cd8d7875fdd834a` |
| `mk/rootfs/etc/passwd` | 26 | `5cba27664958b4261ec7071c47f76b5d66d5aa9a1a5333868658f1f57c3563fb` |
| `mk/rootfs/hello.txt` | 23 | `dcf45e97dd286286fbf80cc3aee978a8a89c97742580c3a26ed76a3df3d70196` |
| `mk/tools/build-toybox.sh` | 1351 | `833249e32a67f11eaa843e5648a22fefc0c9341dd9ad0b1c7d16246a706902f2` |
| `mk/tools/grub.cfg` | 116 | `1ab920b66b22958e18f2c5de38208efd81296506953f64df30af13ea9729e1e0` |
| `mk/user/client-a.c` | 727 | `0155e851d00a702474d779dea6191af6e767224c05152affa1528901a72b8b4d` |
| `mk/user/client-b.c` | 631 | `ba261b9ac0c7cf1df54f987a406c2622821c4645eed88bdde5e5db1df0e35eb3` |
| `mk/user/console.c` | 4844 | `6864ad4a9170f64213abe031babed347c5dc563e0b5e26b0cc56db06cc20187a` |
| `mk/user/fsdemo.c` | 2131 | `57ec7b7d7efb267ce2b1617dc8cda6d61ded3b8bdc5e44a73d8f89d04f4c0651` |
| `mk/user/init.c` | 2823 | `cf69037dbb7b54199fbe66edca0c7b4c067e1d5ecc9e82795e0d063f8a8647a7` |
| `mk/user/launch.c` | 1787 | `e7d113ccd5cf239d590e5cf5ad3054276039b3d58f09ce6d564e46303528de4d` |
| `mk/user/linuxsrv.c` | 46542 | `0b658d7ce8456273609f7576e663f900773eb21e1bb74314729b9e65867abb18` |
| `mk/user/math.c` | 330 | `459ebf8583b742fe35399b6b0fc86aa1fbcabb326bfe4fb1dc243f40aa7aa236` |
| `mk/user/procmgr.c` | 12124 | `1703dde3f70953642dd5ce938d4942b193277da4bac330d129b4973e7decd72c` |
| `mk/user/shell.c` | 5083 | `3eff48012778c3e11ea0579f62c13dff171f057c3f496bb9e7077d8efcdca48b` |
| `mk/user/ulib.h` | 10627 | `3e4ba6aa98bc71c6314ac2584bb6c4ab93361c55bb2ffe5aa9265e9ba864f913` |
| `mk/user/user.ld` | 392 | `a252e29b186b0f53d8a53e6715e833fcccdf326ab3fe1494ba943f06eac0f24d` |
| `mk/user/vfs.c` | 7880 | `1167759a2b8895f367644154d12f58d0dd85c900ecc9c622e1de2c7788bb2f33` |
| `mk/user/vfsc.h` | 1872 | `871a8f7da6009766be0a64c50f22ba2328d0726c51025c4b084ed7fc8570f80c` |

## Build impact

This archive is not a source checkout and cannot build SAND. Keep and use the separate `microkernel.tar.gz` for implementation, build configuration and runtime assets. Restore/extract that archive intact before building; do not try to reconstruct source files from these documentation references.
