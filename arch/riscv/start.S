.section .text.boot,"ax"
.globl _start
_start:
    # RISC-V Image v0.2 for U-Boot booti. Execution skips the header.
    .option push
    .option norvc
    j boot
    .word 0
    .option pop
    .quad 0x200000
    .quad __image_size
    .quad 0
    .word 2, 0
    .quad 0
    .ascii "RISCV\0\0\0"
    .word 0x05435352, 0
boot:
    # Preserve OpenSBI arguments a0 (hart ID) and a1 (device tree).
    la sp, __stack_top
    la t0, __bss_start
    la t1, __bss_end
1:
    bgeu t0, t1, 2f
    sd zero, 0(t0)
    addi t0, t0, 8
    j 1b
2:
    # Fill the unused supervisor stack before the first function call.
    la t0, __stack_bottom
    li t1, 0x5a5a5a5a5a5a5a5a
4:
    sd t1, 0(t0)
    addi t0, t0, 8
    bltu t0, sp, 4b
    call kmain
3:
    wfi
    j 3b
