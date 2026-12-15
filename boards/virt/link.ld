OUTPUT_ARCH(riscv)
ENTRY(_start)
SECTIONS {
    . = 0x80200000;
    .text : { KEEP(*(.text.boot)) *(.text*) }
    .rodata : { *(.rodata* .srodata*) }
    . = ALIGN(4096);
    .data : { *(.data* .sdata*) }
    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.bss* .sbss* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    }
    .stack (NOLOAD) : ALIGN(16) {
        . += 16K;
        __stack_top = .;
    }
}
