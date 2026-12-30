#include "gdt.h"
#include "string.h"

typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} tss64_t;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint64_t base;
} gdt_ptr_t;

_Static_assert(sizeof(tss64_t) == 104, "tss64_t must be exactly 104 bytes");

static uint64_t g_gdt[5] __attribute__((aligned(16)));
static tss64_t  g_tss __attribute__((aligned(16)));
static uint8_t  g_ist1_stack[16384] __attribute__((aligned(16)));
static gdt_ptr_t g_gdt_ptr;

void gdt_init(void) {
    memset(&g_tss, 0, sizeof(g_tss));
    g_tss.ist1 = (uint64_t)(uintptr_t)(g_ist1_stack + sizeof(g_ist1_stack));
    g_tss.iomap_base = (uint16_t)sizeof(tss64_t);

    g_gdt[0] = 0x0000000000000000ull;
    g_gdt[1] = 0x00AF9A000000FFFFull;
    g_gdt[2] = 0x00CF92000000FFFFull;

    uint64_t base = (uint64_t)(uintptr_t)&g_tss;
    uint32_t limit = (uint32_t)(sizeof(tss64_t) - 1u);

    uint64_t tss_low = 0;
    tss_low |= (uint64_t)(limit & 0xFFFFu);
    tss_low |= ((base & 0xFFFFull) << 16);
    tss_low |= (((base >> 16) & 0xFFull) << 32);
    tss_low |= (0x89ull << 40);
    tss_low |= ((uint64_t)((limit >> 16) & 0x0Fu) << 48);
    tss_low |= (((base >> 24) & 0xFFull) << 56);

    uint64_t tss_high = (base >> 32) & 0xFFFFFFFFull;

    g_gdt[3] = tss_low;
    g_gdt[4] = tss_high;

    g_gdt_ptr.limit = (uint16_t)(sizeof(g_gdt) - 1u);
    g_gdt_ptr.base  = (uint64_t)(uintptr_t)g_gdt;

    __asm__ volatile (
        "lgdt %0\n\t"
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        "movw %%ax, %%ss\n\t"
        :
        : "m"(g_gdt_ptr)
        : "rax", "memory"
    );

    uint16_t tss_sel = GDT_TSS_SEL;
    __asm__ volatile ("ltr %0" : : "r"(tss_sel) : "memory");
}
