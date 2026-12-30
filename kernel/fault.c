#include "fault.h"
#include "vbe.h"
#include "ata.h"
#include "etdfs.h"
#include "pit.h"
#include "keyboard.h"
#include "pic.h"
#include "blackbox.h"
#include "heartbeat.h"
#include "shell.h"
#include "commands.h"
#include "gdt.h"

extern void kernel_main(void);

typedef struct {
    const char *name;
    uintptr_t   addr;
} ksym_t;

static void print_hex_val(uint64_t val, uint32_t color) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xFu];
    }
    buf[18] = '\0';
    console_print_color(buf, color);
}

static void print_hex16_val(uint32_t val, uint32_t color) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[7];
    buf[0] = '0';
    buf[1] = 'x';
    buf[2] = hex[(val >> 12) & 0xFu];
    buf[3] = hex[(val >> 8) & 0xFu];
    buf[4] = hex[(val >> 4) & 0xFu];
    buf[5] = hex[val & 0xFu];
    buf[6] = '\0';
    console_print_color(buf, color);
}

static void print_hex32_val(uint32_t val, uint32_t color) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[2 + i] = hex[(val >> ((7 - i) * 4)) & 0xFu];
    }
    buf[10] = '\0';
    console_print_color(buf, color);
}

uint64_t fault_read_cr2(void) {
    uint64_t val = 0;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(val));
    return val;
}

uint64_t fault_read_cr0(void) {
    uint64_t val = 0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(val));
    return val;
}

uint64_t fault_read_cr4(void) {
    uint64_t val = 0;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(val));
    return val;
}

static void print_nearest_symbol(uint64_t rip) {
    if (rip == 0) {
        console_print_color("NEAR: (null instruction pointer - indirect jump or call to 0x0)\n", COLOR_LIGHT_GRAY);
        return;
    }

    const ksym_t syms[] = {
        { "kernel_main",           (uintptr_t)kernel_main },
        { "gdt_init",              (uintptr_t)gdt_init },
        { "idt_init",              (uintptr_t)idt_init },
        { "isr_handler",           (uintptr_t)isr_handler },
        { "kernel_panic",          (uintptr_t)kernel_panic },
        { "pic_init",              (uintptr_t)pic_init },
        { "pit_init",              (uintptr_t)pit_init },
        { "keyboard_init",         (uintptr_t)keyboard_init },
        { "ata_init",              (uintptr_t)ata_init },
        { "ata_read_sectors",      (uintptr_t)ata_read_sectors },
        { "ata_write_sectors",     (uintptr_t)ata_write_sectors },
        { "etdfs_init",            (uintptr_t)etdfs_init },
        { "blackbox_init",         (uintptr_t)blackbox_init },
        { "blackbox_print_status", (uintptr_t)blackbox_print_status },
        { "heartbeat_init",        (uintptr_t)heartbeat_init },
        { "vbe_init",              (uintptr_t)vbe_init },
        { "vbe_fill_rect",         (uintptr_t)vbe_fill_rect },
        { "shell_run",             (uintptr_t)shell_run },
        { "cmd_disks",             (uintptr_t)cmd_disks },
        { "cmd_disktest",          (uintptr_t)cmd_disktest },
        { "cmd_diskread",          (uintptr_t)cmd_diskread },
        { "cmd_reboot",            (uintptr_t)cmd_reboot },
    };

    const char *best_name = NULL;
    uint64_t best_diff = 0x2000ull;

    for (size_t i = 0; i < sizeof(syms) / sizeof(syms[0]); i++) {
        uint64_t addr = (uint64_t)syms[i].addr;
        if (rip >= addr) {
            uint64_t diff = rip - addr;
            if (diff < best_diff) {
                best_diff = diff;
                best_name = syms[i].name;
            }
        }
    }

    if (best_name != NULL) {
        console_print_color("NEAR: ", COLOR_LIGHT_GRAY);
        console_print_color(best_name, COLOR_WHITE);
        console_print_color(" + ", COLOR_LIGHT_GRAY);
        print_hex32_val((uint32_t)best_diff, COLOR_WHITE);
        console_print_color("\n", COLOR_LIGHT_GRAY);
    } else {
        console_print_color("NEAR: (no known kernel symbol within 0x2000 bytes of RIP)\n", COLOR_LIGHT_GRAY);
    }
}

static void explain_page_fault(uint64_t err, uint64_t cr2) {
    bool present = (err & (1ull << 0)) != 0;
    bool write   = (err & (1ull << 1)) != 0;
    bool user    = (err & (1ull << 2)) != 0;
    bool rsvd    = (err & (1ull << 3)) != 0;
    bool fetch   = (err & (1ull << 4)) != 0;

    console_print_color("Page Fault at ", COLOR_WHITE);
    print_hex_val(cr2, COLOR_WHITE);
    console_print_color(":\n", COLOR_WHITE);

    console_print_color(user ? "User code" : "Kernel code", COLOR_LIGHT_GRAY);
    if (fetch) {
        console_print_color(" tried to EXECUTE", COLOR_LIGHT_GRAY);
    } else if (write) {
        console_print_color(" tried to WRITE to", COLOR_LIGHT_GRAY);
    } else {
        console_print_color(" tried to READ from", COLOR_LIGHT_GRAY);
    }

    if (rsvd) {
        console_print_color(" a page with reserved table bits set", COLOR_LIGHT_GRAY);
    } else if (present) {
        console_print_color(" a protected/read-only mapped page", COLOR_LIGHT_GRAY);
    } else {
        console_print_color(" an unmapped address", COLOR_LIGHT_GRAY);
    }

    if (cr2 == 0) {
        console_print_color(" (NULL pointer dereference).\n", COLOR_LIGHT_GRAY);
    } else if (cr2 < 0x1000ull) {
        console_print_color(" (likely a NULL struct pointer dereference).\n", COLOR_LIGHT_GRAY);
    } else {
        console_print_color(".\n", COLOR_LIGHT_GRAY);
    }
}

static void explain_selector_fault(const char *name, uint64_t err) {
    console_print_color(name, COLOR_WHITE);
    console_print_color(":\n", COLOR_WHITE);

    if (err == 0) {
        console_print_color("No segment selector reported. Likely a non-canonical address, misaligned access, or privileged instruction.\n", COLOR_LIGHT_GRAY);
        return;
    }

    bool ext = (err & 1ull) != 0;
    uint32_t tbl = (uint32_t)((err >> 1) & 0x3ull);
    uint32_t idx = (uint32_t)((err >> 3) & 0x1FFFull);

    if (ext) {
        console_print_color("Triggered by an external event while referencing ", COLOR_LIGHT_GRAY);
    } else {
        console_print_color("CPU faulted while referencing ", COLOR_LIGHT_GRAY);
    }

    if (tbl == 1u || tbl == 3u) {
        console_print_color("IDT vector ", COLOR_LIGHT_GRAY);
        print_hex16_val(idx, COLOR_WHITE);
        if (idx == 6u) {
            console_print_color(" (#UD - invalid opcode or disabled SSE before IDT load).\n", COLOR_LIGHT_GRAY);
        } else if (idx == 14u) {
            console_print_color(" (#PF - page fault before IDT load).\n", COLOR_LIGHT_GRAY);
        } else {
            console_print_color(" (missing or invalid IDT gate).\n", COLOR_LIGHT_GRAY);
        }
    } else if (tbl == 2u) {
        console_print_color("LDT selector index ", COLOR_LIGHT_GRAY);
        print_hex16_val(idx, COLOR_WHITE);
        console_print_color(".\n", COLOR_LIGHT_GRAY);
    } else {
        console_print_color("GDT selector index ", COLOR_LIGHT_GRAY);
        print_hex16_val(idx, COLOR_WHITE);
        console_print_color(" (check CS/DS/SS/TSS descriptors).\n", COLOR_LIGHT_GRAY);
    }
}

void fault_translate_and_print(const registers_t *regs, uint64_t cr2) {
    if (!regs) {
        console_print_color("Manual panic triggered from shell. No CPU fault occurred.\n", COLOR_LIGHT_GRAY);
        return;
    }

    uint64_t vec = regs->int_no;
    uint64_t err = regs->err_code;

    switch (vec) {
        case 0:
            console_print_color("Division By Zero: code executed DIV/IDIV with divisor 0 or overflowed the quotient.\n", COLOR_LIGHT_GRAY);
            break;
        case 1:
            console_print_color("Debug Trap: hardware breakpoint or single-step flag (TF) fired.\n", COLOR_LIGHT_GRAY);
            break;
        case 2:
            console_print_color("Non-Maskable Interrupt: critical hardware or platform alert signaled.\n", COLOR_LIGHT_GRAY);
            break;
        case 3:
            console_print_color("Breakpoint: INT3 instruction reached.\n", COLOR_LIGHT_GRAY);
            break;
        case 4:
            console_print_color("Overflow: INTO instruction fired with OF=1.\n", COLOR_LIGHT_GRAY);
            break;
        case 5:
            console_print_color("Bound Range Exceeded: index fell outside array bounds.\n", COLOR_LIGHT_GRAY);
            break;
        case 6:
            console_print_color("Invalid Opcode: unknown instruction, jump to garbage data, or SSE executed while CR4.OSFXSR=0.\n", COLOR_LIGHT_GRAY);
            break;
        case 7:
            console_print_color("Device Not Available: FPU/SSE instruction ran while CR0.TS or CR0.EM was set.\n", COLOR_LIGHT_GRAY);
            break;
        case 8:
            console_print_color("Double Fault: a second exception occurred while handling the first (often kernel stack overflow or bad IDT).\n", COLOR_LIGHT_GRAY);
            break;
        case 10:
            explain_selector_fault("Invalid TSS", err);
            break;
        case 11:
            explain_selector_fault("Segment Not Present", err);
            break;
        case 12:
            explain_selector_fault("Stack-Segment Fault", err);
            break;
        case 13:
            explain_selector_fault("General Protection Fault", err);
            break;
        case 14:
            explain_page_fault(err, cr2);
            break;
        case 16:
            console_print_color("x87 Floating-Point Error: unmasked FPU exception.\n", COLOR_LIGHT_GRAY);
            break;
        case 17:
            console_print_color("Alignment Check: unaligned memory access with alignment checking enabled.\n", COLOR_LIGHT_GRAY);
            break;
        case 18:
            console_print_color("Machine Check: CPU detected an unrecoverable hardware error.\n", COLOR_LIGHT_GRAY);
            break;
        case 19:
            console_print_color("SIMD Floating-Point Error: unmasked SSE floating-point exception.\n", COLOR_LIGHT_GRAY);
            break;
        default:
            console_print_color("Unhandled CPU exception vector.\n", COLOR_LIGHT_GRAY);
            break;
    }

    console_print_color("\nINT: ", COLOR_GRAY);
    print_hex32_val((uint32_t)vec, COLOR_WHITE);
    console_print_color("  ERR: ", COLOR_GRAY);
    print_hex32_val((uint32_t)err, COLOR_WHITE);
    console_print_color("  CS:RIP: ", COLOR_GRAY);
    print_hex16_val((uint32_t)regs->cs, COLOR_WHITE);
    console_print_color(":", COLOR_GRAY);
    print_hex_val(regs->rip, COLOR_WHITE);
    console_print_color("\n", COLOR_GRAY);

    console_print_color("CR2: ", COLOR_GRAY);
    print_hex_val(cr2, COLOR_WHITE);
    console_print_color("  RSP: ", COLOR_GRAY);
    print_hex_val(regs->rsp, COLOR_WHITE);
    console_print_color("\n", COLOR_GRAY);

    console_print_color("CR0: ", COLOR_GRAY);
    print_hex_val(fault_read_cr0(), COLOR_WHITE);
    console_print_color("  CR4: ", COLOR_GRAY);
    print_hex_val(fault_read_cr4(), COLOR_WHITE);
    console_print_color("\n", COLOR_GRAY);

    console_print_color("FLG: ", COLOR_GRAY);
    print_hex_val(regs->rflags, COLOR_WHITE);
    console_print_color("\n", COLOR_GRAY);

    print_nearest_symbol(regs->rip);
}
