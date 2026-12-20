# Void Linux Dependencies for SAND Microkernel

## Required Packages

### Build Toolchain
```bash
xbps-install -S gcc make binutils nasm ld.lld
```

### Cross-compilation (if building for different target)
```bash
xbps-install -S cross-x86_64-musl-gcc
```

### QEMU for Testing
```bash
xbps-install -S qemu
```

### Additional Tools
```bash
xbps-install -S mtools grub-i386-efi grub-x86_64-efi ovmf
```

### For musl-linked test programs
```bash
xbps-install -S musl musl-devel
```

### For Toybox (userspace utilities)
```bash
xbps-install -S toybox
```

## Complete Installation Command

```bash
sudo xbps-install -S gcc make binutils nasm qemu mtools grub-i386-efi grub-x86_64-efi ovmf musl musl-devel toybox
```

## Optional: For UEFI Testing
```bash
sudo xbps-install -S edk2-ovmf
```

## Build Commands

```bash
cd /home/user/sand/src
make clean
make           # Build kernel and userspace
make run       # BIOS boot with VirtIO block device
make run-efi   # UEFI boot (requires OVMF)
```

## Notes

- The project uses `musl-gcc` for static linking of Linux compatibility test programs
- UEFI boot requires `grub-*-efi`, `mtools`, and `ovmf` (OVMF/EDK2)
- The `make run` command uses `-device virtio-blk-pci` for the block device
- Current kernel uses 4 GiB identity mapping (boot.asm pd0-pd3)

## Current Status (Phase 4a)

✅ **PCI enumeration** - Finds VirtIO block device (1af4:1001)
✅ **VirtIO device detection** - Legacy ID 0x1001 with modern MMIO at BAR1
✅ **PCI capability parsing** - Finds modern virtio-pci capabilities (notify, ISR, device config, PCI config)
✅ **Legacy queue setup** - PFN register, 256 descriptors, 2 contiguous pages
✅ **Modern notify/ISR registration** - For transitional devices
✅ **Device initialization** - Status DRIVER_OK, capacity 131072 sectors (64MB)
✅ **blkdev service** - Registers, identifies device, capacity/blk_size correct
✅ **ext4fs service** - Starts and reads superblock

❌ **Queue processing** - Device doesn't process submitted requests (both legacy and modern notify fail)
   - Root cause: QEMU's virtio-blk-pci transitional device (legacy ID 0x1001) doesn't process queues via either legacy I/O port notify or modern MMIO notify capability
   - Workaround needed: Try different QEMU configuration, use AHCI instead, or debug further

## Next Steps for Phase 4a

1. **Debug queue processing** - Try different QEMU flags, check VirtIO spec compliance
2. **Complete ext4fs** - Implement read_file, write_file, create, unlink, mkdir, rmdir
3. **VFS mount integration** - Mount table, path resolution across mount points
4. **Init/launch integration** - Spawn blkdev with SPAWN_BLK, mount rootfs from block device
5. **Kernel command line** - root=/dev/vda1 support
