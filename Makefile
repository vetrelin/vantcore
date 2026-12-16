CROSS ?= riscv64-unknown-elf-
OPT ?= -Os
FLAGS = -march=rv64imac_zicsr -mabi=lp64 -mcmodel=medany -mno-relax \
        -ffreestanding -nostdlib -fno-stack-protector -Wall -Wextra -Werror $(OPT) -g
COMMON = kernel/hardware.c lib/string.c fs/vfs.c fs/vantfs.c fs/partition.c kernel/files.c arch/riscv/sv39.c arch/riscv/switch.S kernel/tasks.c user/demo.c arch/riscv/start.S arch/riscv/trap.S arch/riscv/trap.c kernel/main.c kernel/shell.c kernel/fetch.c kernel/memory.c
DEPS = include/hardware.h include/kstring.h include/syscall.h include/block.h include/vfs.h include/tasks.h include/memory.h kernel/logo.h include/console.h include/fetch.h include/trap.h arch/riscv/kernel.ld Makefile
.PHONY: all run mqpro
all: vantcore.elf
mqpro: vantcore-mqpro.Image

define board
$(1).elf: $(COMMON) $(DEPS) boards/$(2)/disk.c boards/$(2)/console.c boards/$(2)/board.h boards/$(2)/link.ld
	$(CROSS)gcc $(FLAGS) -Iinclude -Iboards/$(2) -T boards/$(2)/link.ld $(COMMON) boards/$(2)/disk.c boards/$(2)/console.c -o $$@
endef
$(eval $(call board,vantcore,virt))
$(eval $(call board,vantcore-mqpro,mqpro))

%.Image: %.elf
	$(CROSS)objcopy -O binary --set-section-flags .stack=alloc,load,contents,data $< $@

PYTHON ?= python3
ifeq ($(OS),Windows_NT)
ifneq ($(wildcard C:/msys64/mingw64/bin/python3.exe),)
PYTHON = C:/msys64/mingw64/bin/python3.exe
endif
endif

# Prefer the newest source. Never overwrite or reformat an old disk.
vantcore-v5.img:
ifneq ($(wildcard vantcore-v4.img),)
	$(PYTHON) tools/fsck.py vantcore-v4.img --upgrade $@
else ifneq ($(wildcard vantcore-v3.img),)
	$(PYTHON) tools/fsck.py vantcore-v3.img --upgrade $@
else ifneq ($(wildcard vantcore-v2.img),)
	$(PYTHON) tools/fsck.py vantcore-v2.img --upgrade $@
else
	$(PYTHON) tools/mkfs.py $@
endif

QEMU = qemu-system-riscv64 -M virt -m 128M -smp 1 -bios default -nographic
DISK ?= vantcore-v5.img
run: vantcore.elf $(DISK)
	$(QEMU) -kernel $< -global virtio-mmio.force-legacy=false -drive file=$(DISK),if=none,format=raw,id=disk0 -device virtio-blk-device,drive=disk0

.PHONY: check-mqpro test
check-mqpro: mqpro
	$(PYTHON) tools/mqpro.py

test: vantcore.Image check-mqpro
	$(PYTHON) tests/fs.py

.PHONY: test-partitions
test-partitions: vantcore.elf
	$(PYTHON) tests/partitions.py

.PHONY: test-storage
test-storage:
	$(PYTHON) tests/storage.py
