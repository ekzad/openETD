bits 64
default rel

extern kernel_main
global _start

section .text
_start:
    cli
    cld
    lea rsp, [rel stack_top]
    xor rbp, rbp
    call kernel_main
.hang:
    cli
    hlt
    jmp .hang

section .bss
align 16
stack_bottom:
    resb 32768
stack_top:
