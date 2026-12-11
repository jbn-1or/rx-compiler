# 手写远跳和远调用探针，不是后端生成的汇编。
.text
.globl main
main:
    addi sp, sp, -16
    sw ra, 12(sp)
    call far_function
    call println_i32
    addi t0, zero, 1
    beq t0, zero, .Lfalse
    lui t6, %hi(.Lfar)
    jalr zero, %lo(.Lfar)(t6)
.Lfalse:
    addi a0, zero, 1
    lw ra, 12(sp)
    addi sp, sp, 16
    jalr zero, 0(ra)
.zero 1044480
.zero 8192
.Lfar:
    addi a0, zero, 0
    lw ra, 12(sp)
    addi sp, sp, 16
    jalr zero, 0(ra)
far_function:
    addi a0, zero, 42
    jalr zero, 0(ra)
