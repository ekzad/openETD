#ifndef OPENETD_IDT_H
#define OPENETD_IDT_H

#include "types.h"

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
} __attribute__((packed)) registers_t;

typedef void (*isr_handler_t)(registers_t *regs);

void idt_init(void);
void register_interrupt_handler(uint8_t n, isr_handler_t handler);
void isr_handler(registers_t *regs);
void kernel_panic(const char *message, registers_t *regs);
void kernel_panic_fault(const char *message, registers_t *regs, uint64_t cr2);

#endif
