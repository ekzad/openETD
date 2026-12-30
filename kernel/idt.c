#include "idt.h"
#include "pic.h"
#include "vbe.h"
#include "blackbox.h"
#include "heartbeat.h"
#include "fault.h"

#ifndef OPENETD_VERSION
#define OPENETD_VERSION "0.5"
#endif

typedef struct {
    uint16_t offset_low;
    uint16_t sel;
    uint8_t  ist;
    uint8_t  flags;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed)) idt_entry_t;

typedef struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) idt_ptr_t;

static idt_entry_t   idt[256];
static idt_ptr_t     idt_ptr;
static isr_handler_t interrupt_handlers[256];

extern void isr0(void);  extern void isr1(void);  extern void isr2(void);  extern void isr3(void);
extern void isr4(void);  extern void isr5(void);  extern void isr6(void);  extern void isr7(void);
extern void isr8(void);  extern void isr9(void);  extern void isr10(void); extern void isr11(void);
extern void isr12(void); extern void isr13(void); extern void isr14(void); extern void isr16(void);
extern void isr17(void); extern void isr18(void); extern void isr19(void);
extern void irq0_stub(void);
extern void irq1_stub(void);

static const char *exception_messages[32] = {
    "Division By Zero", "Debug", "Non Maskable Interrupt", "Breakpoint",
    "Into Detected Overflow", "Out of Bounds", "Invalid Opcode", "No Coprocessor",
    "Double Fault", "Coprocessor Segment Overrun", "Bad TSS", "Segment Not Present",
    "Stack Fault", "General Protection Fault", "Page Fault", "Unknown Interrupt",
    "Coprocessor Fault", "Alignment Check", "Machine Check", "SIMD Floating-Point",
    "Virtualization", "Control Protection", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Hypervisor Injection", "VMM Communication", "Security Exception", "Reserved"
};

static void idt_set_gate(uint8_t num, uint64_t base, uint16_t sel, uint8_t ist, uint8_t flags) {
    idt[num].offset_low  = (uint16_t)(base & 0xFFFFu);
    idt[num].sel         = sel;
    idt[num].ist         = (uint8_t)(ist & 0x07u);
    idt[num].flags       = flags;
    idt[num].offset_mid  = (uint16_t)((base >> 16) & 0xFFFFu);
    idt[num].offset_high = (uint32_t)((base >> 32) & 0xFFFFFFFFu);
    idt[num].zero        = 0;
}

void idt_init(void) {
    uint16_t code_sel;
    __asm__ volatile ("mov %%cs, %0" : "=r"(code_sel));

    idt_ptr.limit = (uint16_t)(sizeof(idt_entry_t) * 256 - 1);
    idt_ptr.base  = (uint64_t)(uintptr_t)&idt;

    for (int i = 0; i < 256; i++) {
        interrupt_handlers[i] = NULL;
        idt_set_gate((uint8_t)i, 0, code_sel, 0, 0x00);
    }

    idt_set_gate(0,  (uint64_t)(uintptr_t)isr0,  code_sel, 0, 0x8E);
    idt_set_gate(1,  (uint64_t)(uintptr_t)isr1,  code_sel, 0, 0x8E);
    idt_set_gate(2,  (uint64_t)(uintptr_t)isr2,  code_sel, 1, 0x8E);
    idt_set_gate(3,  (uint64_t)(uintptr_t)isr3,  code_sel, 0, 0x8E);
    idt_set_gate(4,  (uint64_t)(uintptr_t)isr4,  code_sel, 0, 0x8E);
    idt_set_gate(5,  (uint64_t)(uintptr_t)isr5,  code_sel, 0, 0x8E);
    idt_set_gate(6,  (uint64_t)(uintptr_t)isr6,  code_sel, 0, 0x8E);
    idt_set_gate(7,  (uint64_t)(uintptr_t)isr7,  code_sel, 0, 0x8E);
    idt_set_gate(8,  (uint64_t)(uintptr_t)isr8,  code_sel, 1, 0x8E);
    idt_set_gate(9,  (uint64_t)(uintptr_t)isr9,  code_sel, 0, 0x8E);
    idt_set_gate(10, (uint64_t)(uintptr_t)isr10, code_sel, 0, 0x8E);
    idt_set_gate(11, (uint64_t)(uintptr_t)isr11, code_sel, 0, 0x8E);
    idt_set_gate(12, (uint64_t)(uintptr_t)isr12, code_sel, 0, 0x8E);
    idt_set_gate(13, (uint64_t)(uintptr_t)isr13, code_sel, 0, 0x8E);
    idt_set_gate(14, (uint64_t)(uintptr_t)isr14, code_sel, 0, 0x8E);
    idt_set_gate(16, (uint64_t)(uintptr_t)isr16, code_sel, 0, 0x8E);
    idt_set_gate(17, (uint64_t)(uintptr_t)isr17, code_sel, 0, 0x8E);
    idt_set_gate(18, (uint64_t)(uintptr_t)isr18, code_sel, 1, 0x8E);
    idt_set_gate(19, (uint64_t)(uintptr_t)isr19, code_sel, 0, 0x8E);

    idt_set_gate(32, (uint64_t)(uintptr_t)irq0_stub, code_sel, 0, 0x8E);
    idt_set_gate(33, (uint64_t)(uintptr_t)irq1_stub, code_sel, 0, 0x8E);

    __asm__ volatile ("lidt %0" : : "m"(idt_ptr) : "memory");
}

void register_interrupt_handler(uint8_t n, isr_handler_t handler) {
    interrupt_handlers[n] = handler;
}

void kernel_panic_fault(const char *message, registers_t *regs, uint64_t cr2) {
    __asm__ volatile ("cli");

    uint32_t vec = regs ? (uint32_t)regs->int_no : 0u;
    uint64_t rip = regs ? regs->rip : 0ull;
    blackbox_mark_panic(vec, rip, cr2);

    heartbeat_set_enabled(false);
    console_set_scroll_top(0);
    console_set_bottom_reserve(0);
    fb_fill_red(vbe_get_fb());
    console_set_cursor(0, 0);

    console_print_color("\n================ openETD PANIC (v" OPENETD_VERSION ") ================\n", COLOR_RED);
    console_print_color("REASON: ", COLOR_RED);
    console_print_color(message ? message : "Unspecified fatal kernel fault", COLOR_WHITE);
    console_print_color("\n\n", COLOR_WHITE);
    fault_translate_and_print(regs, cr2);
    console_print_color("\nRECOVERY: Event saved to ETDB blackbox ring buffer.\n", COLOR_LIGHT_GRAY);
    console_print_color("          Reboot and run 'blackbox' to inspect recorded events.\n", COLOR_LIGHT_GRAY);
    console_print_color("System halted.\n", COLOR_RED);
    for (;;) __asm__ volatile ("hlt");
}

void kernel_panic(const char *message, registers_t *regs) {
    uint64_t cr2 = regs ? fault_read_cr2() : 0ull;
    kernel_panic_fault(message, regs, cr2);
}

void isr_handler(registers_t *regs) {
    if (!regs) {
        kernel_panic("Null interrupt frame passed to isr_handler", NULL);
    }

    if (regs->int_no < 32) {
        const char *msg = exception_messages[regs->int_no];
        kernel_panic(msg, regs);
    }

    if (regs->int_no < 256 && interrupt_handlers[regs->int_no] != NULL) {
        interrupt_handlers[regs->int_no](regs);
    }

    if (regs->int_no >= 32 && regs->int_no <= 47) {
        uint8_t irq = (uint8_t)(regs->int_no - 32);
        if (irq == 7u) {
            outb(0x20, 0x0B);
            if (!(inb(0x20) & 0x80u)) return;
        } else if (irq == 15u) {
            outb(0xA0, 0x0B);
            if (!(inb(0xA0) & 0x80u)) {
                outb(0x20, 0x20);
                return;
            }
        }
        pic_send_eoi(irq);
    }
}
