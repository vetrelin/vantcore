.section .text
.balign 4
.globl run_slice
# a0 -> x[32], kernel sp, user pc. SIE is clear during scheduling.
run_slice:
    addi sp, sp, -128
    sd x1, 0(sp)
    sd x3, 8(sp)
    sd x4, 16(sp)
    sd x8, 24(sp)
    sd x9, 32(sp)
    sd x18, 40(sp)
    sd x19, 48(sp)
    sd x20, 56(sp)
    sd x21, 64(sp)
    sd x22, 72(sp)
    sd x23, 80(sp)
    sd x24, 88(sp)
    sd x25, 96(sp)
    sd x26, 104(sp)
    sd x27, 112(sp)
    sd sp, 256(a0)
    csrw sscratch, a0
    la t0, user_trap
    csrw stvec, t0
    li t0, 0x100
    csrc sstatus, t0
    li t0, 32
    csrs sstatus, t0
    mv t0, a0
    ld t1, 264(t0)
    csrw sepc, t1
    ld x1, 8(t0)
    ld x2, 16(t0)
    ld x3, 24(t0)
    ld x4, 32(t0)
    ld x6, 48(t0)
    ld x7, 56(t0)
    ld x8, 64(t0)
    ld x9, 72(t0)
    ld x10, 80(t0)
    ld x11, 88(t0)
    ld x12, 96(t0)
    ld x13, 104(t0)
    ld x14, 112(t0)
    ld x15, 120(t0)
    ld x16, 128(t0)
    ld x17, 136(t0)
    ld x18, 144(t0)
    ld x19, 152(t0)
    ld x20, 160(t0)
    ld x21, 168(t0)
    ld x22, 176(t0)
    ld x23, 184(t0)
    ld x24, 192(t0)
    ld x25, 200(t0)
    ld x26, 208(t0)
    ld x27, 216(t0)
    ld x28, 224(t0)
    ld x29, 232(t0)
    ld x30, 240(t0)
    ld x31, 248(t0)
    ld t0, 40(t0)
    sret

.balign 4
user_trap:
    # Never use the user stack to save supervisor state.
    csrrw t0, sscratch, t0
    sd x1, 8(t0)
    sd x2, 16(t0)
    sd x3, 24(t0)
    sd x4, 32(t0)
    sd x6, 48(t0)
    sd x7, 56(t0)
    sd x8, 64(t0)
    sd x9, 72(t0)
    sd x10, 80(t0)
    sd x11, 88(t0)
    sd x12, 96(t0)
    sd x13, 104(t0)
    sd x14, 112(t0)
    sd x15, 120(t0)
    sd x16, 128(t0)
    sd x17, 136(t0)
    sd x18, 144(t0)
    sd x19, 152(t0)
    sd x20, 160(t0)
    sd x21, 168(t0)
    sd x22, 176(t0)
    sd x23, 184(t0)
    sd x24, 192(t0)
    sd x25, 200(t0)
    sd x26, 208(t0)
    sd x27, 216(t0)
    sd x28, 224(t0)
    sd x29, 232(t0)
    sd x30, 240(t0)
    sd x31, 248(t0)
    csrr t1, sscratch
    sd t1, 40(t0)
    csrr t1, sepc
    sd t1, 264(t0)
    ld sp, 256(t0)
    csrw sscratch, zero
    la t1, trap_entry
    csrw stvec, t1
    ld x1, 0(sp)
    ld x3, 8(sp)
    ld x4, 16(sp)
    ld x8, 24(sp)
    ld x9, 32(sp)
    ld x18, 40(sp)
    ld x19, 48(sp)
    ld x20, 56(sp)
    ld x21, 64(sp)
    ld x22, 72(sp)
    ld x23, 80(sp)
    ld x24, 88(sp)
    ld x25, 96(sp)
    ld x26, 104(sp)
    ld x27, 112(sp)
    addi sp, sp, 128
    csrr a0, scause
    ret
