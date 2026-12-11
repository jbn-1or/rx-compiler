# Handwritten toolchain probe: print 42, then return from the machine entry.
.text
.globl main
main:
    addi sp, sp, -16
    sw   ra, 12(sp)
    li   a0, 42
    call println_i32
    li   a0, 0
    lw   ra, 12(sp)
    addi sp, sp, 16
    ret
