CROSS ?= riscv64-unknown-elf-
FLAGS = -march=rv64imac_zicsr -mabi=lp64 -mcmodel=medany -mno-relax \
        -ffreestanding -nostdlib -fno-stack-protector -Wall -Wextra -Werror -Og -g
COMMON = fs/vfs.c fs/vantfs.c kernel/files.c arch/riscv/sv39.c arch/riscv/switch.S kernel/tasks.c user/demo.c arch/riscv/start.S arch/riscv/trap.S arch/riscv/trap.c kernel/main.c kernel/shell.c kernel/fetch.c kernel/memory.c
DEPS = include/syscall.h include/block.h include/vfs.h include/tasks.h include/memory.h kernel/logo.h include/console.h include/fetch.h include/trap.h arch/riscv/kernel.ld Makefile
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

# A new image starts with two identical empty catalogs. Never truncate an existing image.
vantcore.img:
ifeq ($(OS),Windows_NT)
	powershell.exe -NoProfile -Command "$$f=[IO.File]::Open('vantcore.img','CreateNew'); try { $$f.SetLength(4194304); foreach ($$p in 0,4096) { $$f.Position=$$p; $$f.Write([Text.Encoding]::ASCII.GetBytes('VFS1'),0,4) } } finally { $$f.Dispose() }"
else
	python3 tools/mkfs.py $@
endif

QEMU = qemu-system-riscv64 -M virt -m 128M -smp 1 -bios default -nographic
run: vantcore.elf vantcore.img
	$(QEMU) -kernel $< -global virtio-mmio.force-legacy=false -drive file=vantcore.img,if=none,format=raw,id=disk0 -device virtio-blk-device,drive=disk0

.PHONY: test
test: vantcore.Image mqpro
	python3 tests/fs.py
