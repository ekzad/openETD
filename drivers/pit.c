#include "pit.h"
#include "idt.h"
#include "heartbeat.h"

static volatile uint32_t system_ticks = 0;
static uint32_t pit_hz = 100u;

static void pit_callback(registers_t *regs) {
    (void)regs;
    system_ticks++;
    heartbeat_tick();
}

void pit_init(uint32_t frequency) {
    if (frequency < 19u) frequency = 19u;
    if (frequency > 1193180u) frequency = 1193180u;
    pit_hz = frequency;

    register_interrupt_handler(32, pit_callback);

    uint32_t divisor = 1193180u / frequency;
    outb(0x43, 0x36);
    outb(0x40, (uint8_t)(divisor & 0xFFu));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFFu));
}

uint32_t pit_get_ticks(void) {
    return system_ticks;
}

uint32_t pit_get_hz(void) {
    return pit_hz;
}

void pit_sleep_ticks(uint32_t ticks) {
    uint32_t start = system_ticks;
    while ((uint32_t)(system_ticks - start) < ticks) {
        __asm__ volatile ("hlt");
    }
}
