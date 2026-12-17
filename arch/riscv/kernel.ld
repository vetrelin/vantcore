OUTPUT_ARCH(riscv)
ENTRY(_start)
SECTIONS {
    . = RAM_BASE + 0x200000;
    __image_start = .;
    .text : { KEEP(*(.text.boot)) *(.text*) }
    .rodata : { *(.rodata* .srodata*) }
    . = ALIGN(4096);
    .user : {
        __user_start = .;
        KEEP(*(.user))
        KEEP(*(.user.copy))
    }
    ASSERT(SIZEOF(.user) <= 4096, "demo must fit one page")
    . = ALIGN(4096);
    __writable_start = .;
    .data : { *(.data* .sdata*) }
    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.bss* .sbss* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    }
    .stack (NOLOAD) : ALIGN(16) {
        __stack_bottom = .;
        . += 16K;
        __stack_top = .;
    }
    __image_size = __stack_top - __image_start;
}
