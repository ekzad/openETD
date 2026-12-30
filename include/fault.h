#ifndef OPENETD_FAULT_H
#define OPENETD_FAULT_H

#include "idt.h"

void fault_translate_and_print(const registers_t *regs, uint64_t cr2);
uint64_t fault_read_cr2(void);
uint64_t fault_read_cr0(void);
uint64_t fault_read_cr4(void);

#endif
