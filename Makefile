CROSS ?= riscv64-unknown-elf-
FLAGS = -march=rv64imac_zicsr -mabi=lp64 -mcmodel=medany -mno-relax \
        -ffreestanding -nostdlib -fno-stack-protector -Wall -Wextra -Werror -Og -g
COMMON = arch/riscv/sv39.c arch/riscv/switch.S kernel/tasks.c user/demo.c arch/riscv/start.S arch/riscv/trap.S arch/riscv/trap.c kernel/main.c kernel/shell.c kernel/fetch.c kernel/memory.c
DEPS = include/tasks.h  include/memory.h kernel/logo.h include/console.h include/fetch.h include/trap.h arch/riscv/kernel.ld Makefile
.PHONY: all run mqpro
all: vantcore.elf
mqpro: vantcore-mqpro.Image

define board
$(1).elf: $(COMMON) $(DEPS) boards/$(2)/console.c boards/$(2)/board.h boards/$(2)/link.ld
	$(CROSS)gcc $(FLAGS) -Iinclude -Iboards/$(2) -T boards/$(2)/link.ld $(COMMON) boards/$(2)/console.c -o $$@
endef
$(eval $(call board,vantcore,virt))
$(eval $(call board,vantcore-mqpro,mqpro))

%.Image: %.elf
	$(CROSS)objcopy -O binary --set-section-flags .stack=alloc,load,contents,data $< $@

run: vantcore.elf
	qemu-system-riscv64 -M virt -m 128M -smp 1 -bios default -nographic -kernel $<
