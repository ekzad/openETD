#ifndef OPENETD_GDT_H
#define OPENETD_GDT_H

#include "types.h"

#define GDT_KERNEL_CODE_SEL 0x08u
#define GDT_KERNEL_DATA_SEL 0x10u
#define GDT_TSS_SEL         0x18u

void gdt_init(void);

#endif
