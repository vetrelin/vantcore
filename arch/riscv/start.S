.section .text.boot,"ax"
.globl _start
_start:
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
    call kmain
3:
    wfi
    j 3b
