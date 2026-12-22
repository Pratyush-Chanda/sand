OUT = out

# disk.img is a generated ext4 image (populated from diskroot/). It is intentionally not
# tracked in git; see .gitignore. `make run` / `make run-shell` need it for the virtio-blk
# device, so they depend on it.
DISK_IMG   = disk.img
DISK_ROOT  = diskroot

# DEBUG=1 builds the kernel with -DSAND_DEBUG, enabling the serial debug print helpers
# (kputs/khex/kdec/print) in kernel_internal.h. With DEBUG=0 (default) they compile to
# no-ops so driver debug output is compiled out.
DEBUG ?= 0

KFLAGS = -std=gnu11 -O2 -Wall -Wextra -ffreestanding -fno-pic -fno-pie -mno-red-zone \
         -mno-sse -mno-mmx -fno-stack-protector -fno-asynchronous-unwind-tables \
         -fno-tree-loop-distribute-patterns -nostdlib
ifeq ($(DEBUG),1)
KFLAGS += -DSAND_DEBUG
endif

USER_PROGS = init console math client-a client-b vfs fsdemo procmgr launch launch-ns linuxsrv shell ns-test ns-srv elf-test esc-test ramfs fs-test blkdev ext4fs
USER_ELFS  = $(addprefix $(OUT)/bin/,$(USER_PROGS))

all: $(OUT)/kernel.elf $(OUT)/initrd.tar

$(OUT) $(OUT)/bin:
	mkdir -p $@

# ---- kernel ----------------------------------------------------------------
$(OUT)/boot.o: boot.asm | $(OUT)
	nasm -f elf64 $< -o $@

$(OUT)/kernel.o: kernel.c abi.h | $(OUT)
	gcc $(KFLAGS) -c $< -o $@

$(OUT)/pci.o: pci.c abi.h | $(OUT)
	gcc $(KFLAGS) -c $< -o $@

$(OUT)/virtio.o: virtio.c abi.h | $(OUT)
	gcc $(KFLAGS) -c $< -o $@

$(OUT)/virtio_blk.o: virtio_blk.c abi.h | $(OUT)
	gcc $(KFLAGS) -c $< -o $@

$(OUT)/kernel64.elf: $(OUT)/boot.o $(OUT)/kernel.o $(OUT)/pci.o $(OUT)/virtio.o $(OUT)/virtio_blk.o linker.ld
	ld -n -z max-page-size=0x1000 -T linker.ld -o $@ $(OUT)/boot.o $(OUT)/kernel.o $(OUT)/pci.o $(OUT)/virtio.o $(OUT)/virtio_blk.o

$(OUT)/kernel.elf: $(OUT)/kernel64.elf
	objcopy -O elf32-i386 $< $@

# ---- userspace programs (separate ELF executables) ---------------------------
$(OUT)/bin/%.o: user/%.c user/ulib.h abi.h | $(OUT)/bin
	gcc $(KFLAGS) -c $< -o $@

$(USER_ELFS): $(OUT)/bin/%: $(OUT)/bin/%.o user/user.ld
	ld -n -z max-page-size=0x1000 -T user/user.ld -o $@ $<

# ---- Linux test programs: run under the Linux personality (loaded from /linux) -------------
# hello-raw: no libc. hello-musl: needs musl-gcc (apt: musl-tools, dnf: musl-gcc). Linux programs
# must be static, non-PIE, and linked to start at 0x40000000, where this OS loads programs.
LINUX_TESTS = hello-raw
MUSL_GCC := $(shell command -v musl-gcc)
ifneq ($(MUSL_GCC),)
LINUX_TESTS += hello-musl proc-test spin syscall-nr-test file-test
endif
LINUX_ELFS = $(addprefix $(OUT)/linux/,$(LINUX_TESTS))
LINUX_BIN  = $(wildcard linux-bin/*)          # extra Linux programs, e.g. from tools/build-toybox.sh

$(OUT)/linux:
	mkdir -p $@
$(OUT)/linux/hello-raw.o: linux-tests/hello-raw.c | $(OUT)/linux
	gcc $(KFLAGS) -c $< -o $@
$(OUT)/linux/hello-raw: $(OUT)/linux/hello-raw.o user/user.ld
	ld -n -z max-page-size=0x1000 -T user/user.ld -o $@ $<
$(addprefix $(OUT)/linux/,hello-musl proc-test spin syscall-nr-test file-test): $(OUT)/linux/%: linux-tests/%.c | $(OUT)/linux
	$(MUSL_GCC) -static -O2 -Wl,-Ttext-segment=0x40000000 -Wl,-z,max-page-size=4096 $< -o $@

# ---- broken ELF images for the S13 regression test (built here, never committed) ----
# The host compiler builds this one ordinary program; it only writes bytes.
$(OUT)/mkbadelf: tools/mkbadelf.c | $(OUT)
	gcc -O2 -o $@ $<

# ---- initrd: a ustar tar archive = programs in bin/ + everything in rootfs/ ----------
ROOTFS_FILES = $(shell find rootfs -type f 2>/dev/null)

$(OUT)/initrd.tar: $(USER_ELFS) $(LINUX_ELFS) $(LINUX_BIN) $(ROOTFS_FILES) $(OUT)/mkbadelf
	rm -rf $(OUT)/stage && mkdir -p $(OUT)/stage
	mkdir -p $(OUT)/stage/bin $(OUT)/stage/linux && cp $(USER_ELFS) $(OUT)/stage/bin/ && cp $(LINUX_ELFS) $(LINUX_BIN) $(OUT)/stage/linux/
	$(OUT)/mkbadelf $(OUT)/stage/bin                     # the malformed images the ELF test loads
	cp $(OUT)/bin/client-a "$(OUT)/stage/bin/$$(printf 'esc\033[31m')"   # a file whose name carries an escape byte
	cp -r rootfs/. $(OUT)/stage/
	cd $(OUT)/stage && tar --format=ustar -cf ../initrd.tar $$(find . -type f | sed 's|^\./||' | sort)

# ---- UEFI: GRUB (EFI build) loads the same Multiboot kernel + initrd from a FAT image ----
# Needs: grub-mkstandalone (grub2-mkstandalone on Fedora) with the x86_64-efi modules, mtools,
# and OVMF firmware. Override the variables below if autodetection picks the wrong thing.
GRUB_MKSTANDALONE ?= $(shell command -v grub-mkstandalone || command -v grub2-mkstandalone)
GRUB_DIR ?= $(firstword $(wildcard /usr/lib/grub/x86_64-efi /usr/lib64/grub/x86_64-efi))
OVMF_CODE ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd \
              /usr/share/edk2/ovmf/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.4m.fd))
OVMF_VARS ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_VARS_4M.fd /usr/share/OVMF/OVMF_VARS.fd \
              /usr/share/edk2/ovmf/OVMF_VARS.fd /usr/share/edk2/x64/OVMF_VARS.4m.fd))

# KERNEL_ARGS is passed to the kernel: `make run-efi KERNEL_ARGS=interactive` boots to the shell.
KERNEL_ARGS ?=
# QEMU_TIMEOUT caps how long any qemu invocation (run*/check*) may run, so a hung boot
# cannot block make forever. Override with `make QEMU_TIMEOUT=300 ...`.
QEMU_TIMEOUT ?= 90
.PHONY: $(OUT)/grub.cfg
$(OUT)/grub.cfg: tools/grub.cfg | $(OUT)
	sed 's|@ARGS@|$(KERNEL_ARGS)|' $< > $@.tmp && (cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@)

$(OUT)/esp.img: $(OUT)/kernel.elf $(OUT)/initrd.tar $(OUT)/grub.cfg
	@test -n "$(GRUB_MKSTANDALONE)" || { echo "error: grub-mkstandalone not found. Fedora/Nobara: sudo dnf install grub2-tools-extra   Debian/Ubuntu: sudo apt install grub-common"; exit 1; }
	@test -f "$(GRUB_DIR)/modinfo.sh" || { echo "error: GRUB's x86_64-efi modules not found. Fedora/Nobara: sudo dnf install grub2-efi-x64-modules   Debian/Ubuntu: sudo apt install grub-efi-amd64-bin   (or set GRUB_DIR=)"; exit 1; }
	@command -v mformat >/dev/null || { echo "error: mtools not found. Fedora/Nobara: sudo dnf install mtools   Debian/Ubuntu: sudo apt install mtools"; exit 1; }
	$(GRUB_MKSTANDALONE) -d $(GRUB_DIR) -O x86_64-efi -o $(OUT)/BOOTX64.EFI \
	  --modules="part_gpt part_msdos fat multiboot search search_fs_file normal serial terminal" \
	  "boot/grub/grub.cfg=$(OUT)/grub.cfg"
	rm -f $@ && truncate -s 64M $@ && mformat -i $@ -F ::
	mmd -i $@ ::/EFI ::/EFI/BOOT
	mcopy -i $@ $(OUT)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $@ $(OUT)/kernel.elf ::/kernel.elf
	mcopy -i $@ $(OUT)/initrd.tar ::/initrd.tar

# disk.img: a 64 MiB ext4 image populated from diskroot/ (mke2fs -d). Regenerated when
# diskroot/ changes or when the image is missing. Not tracked in git (see .gitignore).
$(DISK_IMG): $(wildcard $(DISK_ROOT)/*) | $(OUT)
	truncate -s 64M $@ && mke2fs -t ext4 -F -d $(DISK_ROOT) $@

run-efi: $(OUT)/esp.img
	@test -f "$(OVMF_CODE)" -a -f "$(OVMF_VARS)" || { echo "error: OVMF firmware not found. Fedora/Nobara: sudo dnf install edk2-ovmf   Debian/Ubuntu: sudo apt install ovmf   (or set OVMF_CODE= and OVMF_VARS=)"; exit 1; }
	cp $(OVMF_VARS) $(OUT)/vars.fd
	timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -m 256 -machine q35 \
	  -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	  -drive if=pflash,format=raw,file=$(OUT)/vars.fd \
	  -drive file=$(OUT)/esp.img,format=raw,if=virtio \
	  -serial stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot

run: all disk.img
	timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -kernel $(OUT)/kernel.elf -initrd $(OUT)/initrd.tar \
	  -drive file=disk.img,format=raw,if=none,id=hd0 \
	  -device virtio-blk-pci,drive=hd0,queue-size=128 \
	  -nic none \
	  -serial stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot

# interactive: boots to a shell on the serial port (this terminal). Ctrl-A X quits QEMU.
run-shell: all disk.img
	timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -kernel $(OUT)/kernel.elf -initrd $(OUT)/initrd.tar -append interactive \
	  -drive file=disk.img,format=raw,if=none,id=hd0 \
	  -device virtio-blk-pci,drive=hd0,queue-size=128 \
	  -nic none \
	  -serial mon:stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot

clean:
	rm -rf $(OUT)

# ---- S4 regression: boot the demo session and check the name service test's verdict ----
# QEMU exits with a non-zero status (isa-debug-exit), so the verdict in the log is what counts.
check-ns: all
	@timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -kernel $(OUT)/kernel.elf -initrd $(OUT)/initrd.tar \
	  -serial stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot > $(OUT)/ns-check.log 2>&1 || true
	@grep -q '\[ns\] all passed' $(OUT)/ns-check.log || { \
	  echo "FAIL: the name service test did not pass:"; grep '\[ns\]' $(OUT)/ns-check.log || true; exit 1; }
	@grep -q '\[ns\] FAIL' $(OUT)/ns-check.log && { echo "FAIL: a name service check failed"; exit 1; } || true
	@echo "PASS: $$(grep -c '\[ns\] ok' $(OUT)/ns-check.log) name service checks passed"

# ---- S13 regression: boot the demo session and check the ELF loader test's verdict ----
# QEMU exits with a non-zero status (isa-debug-exit), so the verdict in the log is what counts.
check-elf: all
	@timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -kernel $(OUT)/kernel.elf -initrd $(OUT)/initrd.tar \
	  -serial stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot > $(OUT)/elf-check.log 2>&1 || true
	@grep -q '\[elf\] all passed' $(OUT)/elf-check.log || { \
	  echo "FAIL: the ELF loader test did not pass:"; grep '\[elf\]' $(OUT)/elf-check.log || true; exit 1; }
	@grep -q '\[elf\] FAIL' $(OUT)/elf-check.log && { echo "FAIL: an ELF loader check failed"; exit 1; } || true
	@echo "PASS: $$(grep -c '\[elf\] ok' $(OUT)/elf-check.log) ELF loader checks passed"

# ---- S14 regression: boot the demo session and check that no control character reaches
# the serial port, and that the console and the kernel print the filtered forms --------
check-esc: all
	@timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -kernel $(OUT)/kernel.elf -initrd $(OUT)/initrd.tar \
	  -serial stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot > $(OUT)/esc-check.log 2>&1 || true
	@grep -q '\[esc\] all passed' $(OUT)/esc-check.log || { \
	  echo "FAIL: the output filter test did not pass:"; grep '\[esc\]' $(OUT)/esc-check.log || true; exit 1; }
	@grep -q '\[esc\] FAIL' $(OUT)/esc-check.log && { echo "FAIL: an output filter check failed"; exit 1; } || true
	@grep -qF 'A?[31mB' $(OUT)/esc-check.log || { echo "FAIL: the inline escape sequence was not filtered"; exit 1; }
	@grep -qF 'P?]0;t?Q?R' $(OUT)/esc-check.log || { echo "FAIL: the escape sequence in the shared page was not filtered"; exit 1; }
	@grep -qF 'started esc?[31m id' $(OUT)/esc-check.log || { echo "FAIL: the task name was not filtered"; exit 1; }
	@grep -qF "$$(printf '\303\251')" $(OUT)/esc-check.log || { echo "FAIL: the UTF-8 text did not survive the filter"; exit 1; }
	@n=$$(LC_ALL=C tr -d '\11\12\15\40-\176\200-\377' < $(OUT)/esc-check.log | wc -c); \
	  [ "$$n" = 0 ] || { echo "FAIL: $$n control characters reached the serial port"; exit 1; }
	@echo "PASS: $$(grep -c '\[esc\] ok' $(OUT)/esc-check.log) output filter checks passed"

# ---- S16 regression: boot the demo session and check the filesystem test's verdict ----
check-fs: all
	@timeout $(QEMU_TIMEOUT) qemu-system-x86_64 -kernel $(OUT)/kernel.elf -initrd $(OUT)/initrd.tar \
	  -serial stdio -display none \
	  -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot > $(OUT)/fs-check.log 2>&1 || true
	@grep -q '\[fs\] all tests completed' $(OUT)/fs-check.log || { \
	  echo "FAIL: the filesystem test did not pass:"; grep '\[fs\]' $(OUT)/fs-check.log || true; exit 1; }
	@grep -q '\[fs\] .* FAIL' $(OUT)/fs-check.log && { echo "FAIL: a filesystem check failed"; exit 1; } || true
	@echo "PASS: filesystem tests completed (frames leaked: $$(grep 'frames leaked' $(OUT)/fs-check.log | sed 's/.*leaked: //'))"

# ---- syscall-number regression: static check of the dispatch table (no QEMU) ----
check-syscall-nrs:
	@bash tools/check-syscall-nrs.sh

# ---- static regression checks (no QEMU, no userspace run) ----------------------
# Runs every static verification that does not need to boot the kernel.
check-static: check-syscall-nrs
	@echo "check-static: all static checks passed"

.PRECIOUS: $(OUT)/bin/%.o
