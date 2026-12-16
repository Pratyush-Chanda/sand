# Source inventory and integrity reference

Every source file under `src/` is listed below with its size and SHA-256 hash. The hashes were
verified against the files in this checkout; all 38 entries match byte-for-byte.

Use them to confirm that a working tree is unmodified: run `src/tools/check-inventory.sh`, which
compares the working tree with the `Path` column below.

| Path | Size (bytes) | SHA-256 |
|---|---|---:|
| `src/Makefile` | 9435 | `5e48d61d8602e8d811034ea59c67800b5df54e15a25660e1f0e110273d24d2e3` |
| `src/README.md` | 3188 | `6ae62cbad5893d3150e214805f129634f0d22973ffb281646b0e835b329c347e` |
| `src/SECURITY.md` | 7266 | `47683c79a2f75f34957d6b69118514518e30f8e0a1e85cbf691c0d820659ced3` |
| `src/abi.h` | 7747 | `cad2d170f94a4cbb20af2f1433ba61b2fdc8229dc6094d00fdb10c0463e3c9f6` |
| `src/boot.asm` | 3790 | `9d4c3869b2a4170b0ad30b9b161c1f453e88b5c83b9cf07b05d58de5eaa30b0c` |
| `src/docs/linux-syscalls.md` | 5745 | `5e6b1d20aa680661ee4d128a3a5b9d903f6bc00275f0272da18dc88b5edb826c` |
| `src/kernel.c` | 55429 | `2699bebd97856121cdc213c457d4407529bd801b8c96f7c82307781f5046c10d` |
| `src/linker.ld` | 284 | `d15242ac332547e0fe96c85a7d6f393fbb7e16fec32fee865323657f9fa5838c` |
| `src/linux-tests/hello-musl.c` | 574 | `7fc9eddbfc3998eeae1de1ae21a566bf002ea1ea1d62b0eb3d9b45c8537f27ed` |
| `src/linux-tests/hello-raw.c` | 1441 | `82b0810d75064845c7665fa192f18bfc205bb3b0df5a2e0842f75b4079f20356` |
| `src/linux-tests/proc-test.c` | 6674 | `5f160604b8c0e97196dffa75b9f3b6fa3e350e8f538304bd01254a359b7b6ef8` |
| `src/linux-tests/spin.c` | 143 | `b6d1b1b58b98e622c30f2fa8351678af3643ca9c32693cff2a947f9046684f60` |
| `src/rootfs/etc/group` | 10 | `7a696fcfba89a55a6d73fa1a03c7f071fad2141340027b17a25db249e26b9be8` |
| `src/rootfs/etc/motd` | 116 | `83398a172bdbcbd9e8326aa653be50510d6c49e3d38fb9362cd8d7875fdd834a` |
| `src/rootfs/etc/passwd` | 26 | `5cba27664958b4261ec7071c47f76b5d66d5aa9a1a5333868658f1f57c3563fb` |
| `src/rootfs/hello.txt` | 23 | `dcf45e97dd286286fbf80cc3aee978a8a89c97742580c3a26ed76a3df3d70196` |
| `src/tools/build-toybox.sh` | 1571 | `578c203884e68998bcda612a77a1849e487a1a693010790636c815ecb4893765` |
| `src/tools/check-inventory.sh` | 1659 | `5bedf2be20b163acb42fd525fd4e3d4b27df546ee35a63c40c6e7658bf6ee0cf` |
| `src/tools/grub.cfg` | 116 | `1ab920b66b22958e18f2c5de38208efd81296506953f64df30af13ea9729e1e0` |
| `src/tools/mkbadelf.c` | 4842 | `e067ceb999de40945f4f537370180c3984a0b3e36d5a05346c5a0843454f0948` |
| `src/user/client-a.c` | 727 | `0155e851d00a702474d779dea6191af6e767224c05152affa1528901a72b8b4d` |
| `src/user/client-b.c` | 631 | `ba261b9ac0c7cf1df54f987a406c2622821c4645eed88bdde5e5db1df0e35eb3` |
| `src/user/console.c` | 7258 | `f2438e4975c269fc24c788b19f225e36a27e6d134cd1b8b1ffe3193902e18fcf` |
| `src/user/elf-test.c` | 1967 | `2212bd5c38d67a8b2aa9a81dd89525fc1b14d47d0d9f90e5de89eca880ae444e` |
| `src/user/esc-test.c` | 2636 | `a90dcb0a50dd12a7fd276ddc8d9f812cad6e3051a16d95bfe85642b3b222c24d` |
| `src/user/fsdemo.c` | 2131 | `57ec7b7d7efb267ce2b1617dc8cda6d61ded3b8bdc5e44a73d8f89d04f4c0651` |
| `src/user/init.c` | 4450 | `25351e326a23698304964ef5bcbc09553813be64c280348a05f3b6198ef3836e` |
| `src/user/launch.c` | 2275 | `c367f89cf78c452e6292b184db959ed6e2e0a7e322f6397f383fdf13cfbaa6d9` |
| `src/user/linuxsrv.c` | 46706 | `a8c05f75111a815b5b3e68d1edfbb0f38e18bfccdfd544d43a39a0673ab40999` |
| `src/user/math.c` | 330 | `459ebf8583b742fe35399b6b0fc86aa1fbcabb326bfe4fb1dc243f40aa7aa236` |
| `src/user/ns-srv.c` | 651 | `0ae8d17665fb88ec52d52050d28af96831eebfb5cb8806b922f8c959e1291b8a` |
| `src/user/ns-test.c` | 5028 | `519bcda9c0223f2d82eda0833fceea51b7b95f45404e7d105f875c8c6c06b876` |
| `src/user/procmgr.c` | 13322 | `7e4e154b577bf1858c75e0ec689cfb64bf73c77258618dfca682acb44a348dc7` |
| `src/user/shell.c` | 5083 | `3eff48012778c3e11ea0579f62c13dff171f057c3f496bb9e7077d8efcdca48b` |
| `src/user/ulib.h` | 10627 | `3e4ba6aa98bc71c6314ac2584bb6c4ab93361c55bb2ffe5aa9265e9ba864f913` |
| `src/user/user.ld` | 392 | `a252e29b186b0f53d8a53e6715e833fcccdf326ab3fe1494ba943f06eac0f24d` |
| `src/user/vfs.c` | 7880 | `1167759a2b8895f367644154d12f58d0dd85c900ecc9c622e1de2c7788bb2f33` |
| `src/user/vfsc.h` | 1872 | `871a8f7da6009766be0a64c50f22ba2328d0726c51025c4b084ed7fc8570f80c` |

The inventory covers every source file in the source tree; generated output (`src/out/`) and
fetched binaries (`src/linux-bin/`) are not part of it and are not committed. Run
`src/tools/check-inventory.sh` to compare the working tree with these hashes: it prints one
line per path (`OK`, `CHANGED` or `MISSING`) and lists any file under `src/` that is not in the
inventory, which is how a new build input is noticed.
