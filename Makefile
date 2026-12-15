CROSS ?= riscv64-unknown-elf-
FLAGS = -march=rv64imac_zicsr -mabi=lp64 -mcmodel=medany -mno-relax \
        -ffreestanding -nostdlib -fno-stack-protector -Wall -Wextra -Werror -Og -g
SOURCES = arch/riscv/start.S arch/riscv/trap.S arch/riscv/trap.c kernel/main.c boards/virt/console.c

vantcore.elf: $(SOURCES) include/console.h include/trap.h boards/virt/board.h boards/virt/link.ld Makefile
	$(CROSS)gcc $(FLAGS) -Iinclude -Iboards/virt -T boards/virt/link.ld $(SOURCES) -o $@

.PHONY: run
run: vantcore.elf
	qemu-system-riscv64 -M virt -m 128M -smp 1 -bios default -nographic -kernel $<
