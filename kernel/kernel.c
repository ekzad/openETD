/* OpenETD kernel v1
   developed by @ekzad
   What this project is:
    This kernel, at first glance, might be just like the others.
    As an operating system, hardware and computer enthusiast, i deal with stuff like bootloaders, programs, C code
    and installations a lot. Some give you a pleasant experience. Many don't.
    
    Say, grub. a powerful bootloader that WORKS when it works. but ! when it breaks, you might as well say goodbye to your installation depending on your problem
    
    Grub can go: 'symbol not found' or 'grub rescue'. and if you're a beginner with stuff like this, just like me, you'll probably have a stroke fixing it for 12 hours.
    
    That's what this kernel solves. It is not supposed to be simple (at least for a first project), but it is supposed to be easy to debug.
    
    Commands specifically added and made for debugging problems that might bug one.
    Error messages handled well.
    Etc.
    This is.. basically no different than a normal project.
    This project just, solves a problem just like the other ones. but the problem it solves is debugging - for beginners.
    a transparent kernel, made to be debugged by actual humans and not assembly-people


    thanks u for your time.
    
    Goals:
    1.Live heartbeat: background heartbeat with hardware telemetry
    2.Plain-English Fault Translator on the Red Screen: Instead of dumping raw #PF err=0x00000002 and expecting someone to pull out the Intel SDM,
    decode the CPU error bits into human sentences right on the panic screen—e.g.:
    "Page Fault at 0x0000000000000018:
    Kernel code tried to WRITE to an unmapped address (likely a NULL struct pointer dereference)" alongside the symbol/offset nearest RIP
    3.Last-word blackbox:
    Last-Words "Black Box" Ring Buffer in Reserved RAM: Keep a 16 KB static ring buffer at a fixed, un-zeroed physical address across warm resets (reboot command or triple-fault recovery)
    that logs the last ~200 kernel events ([IRQ 21], [ATA read LBA 4], [PANIC]).
    On the next boot, if the magic signature is intact, print "Previous session ended in #GP at 0x... — type blackbox to inspect.
    4.doctor command: conducts full subsystem, drivers etc tests. will have flags so you dont run a full scale investigation on a triple fault you know the reason for 
    
    */

/*
  basically, we solved three things at v1:
  1. Live heartbeat with hardware telemetry [DONE]
  2. Plain-English Fault Translator on the panic screen [DONE]
  3. Last-words blackbox ring buffer in reserved .noinit RAM across warm resets [DONE]
  4. doctor command with flags for targeted subsystem tests [still not done]
*/
#include "tty.h"
#include "blackbox.h"
#include "types.h"
#include "string.h"
#include "vbe.h"
#include "gdt.h"
#include "pic.h"
#include "idt.h"
#include "pit.h"
#include "keyboard.h"
#include "ata.h"
#include "limine.h"
#include "etdfs.h"
#include "shell.h"
#include "fb.h"
#include "heartbeat.h"

#ifndef OPENETD_VERSION
#define OPENETD_VERSION "0.5"
#endif

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start_marker[4] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_revision[3] = LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
volatile struct limine_framebuffer_request openetd_fb_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_hhdm_request openetd_hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_memmap_request openetd_memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end_marker[2] = LIMINE_REQUESTS_END_MARKER;

void *memset(void *dst, int val, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t b = (uint8_t)val;
    for (size_t i = 0; i < n; i++) d[i] = b;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0) return dst;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
}

size_t strlen(const char *s) {
    size_t len = 0;
    if (!s) return 0;
    while (s[len] != '\0') len++;
    return len;
}

int strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (int)(uint8_t)(*a) - (int)(uint8_t)(*b);
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (int)(uint8_t)a[i] - (int)(uint8_t)b[i];
        if (a[i] == '\0') return 0;
    }
    return 0;
}

static void boot_print(const char *s) {
    vp_write(VP_TRACE, s, COLOR_WHITE);
}

static void boot_print_color(const char *s, uint32_t color) {
    vp_write(VP_TRACE, s, color);
}

void kernel_main(void) {
    if (limine_base_revision[2] != 0) {
        for (;;) __asm__ volatile ("cli; hlt");
    }

    openetd_fb_t fb;
    if (!openetd_fb_acquire(&fb)) {
        for (;;) __asm__ volatile ("cli; hlt");
    }

    vbe_init(&fb);
    gdt_init();
    idt_init();
    pic_init();
    console_init();
    console_set_scroll_top(0);
    console_set_bottom_reserve(1);
    vp_init();
    vp_switch(VP_TRACE);
    blackbox_init();

    boot_print_color("openETD Kernel v" OPENETD_VERSION " (Limine x86_64) - boot log\n", COLOR_WHITE);
    boot_print_color("------------------------------------------------------------\n", COLOR_GRAY);

    const char *note = blackbox_recovery_note();
    if (note != NULL) {
        boot_print_color("[WARN] ", COLOR_RED);
        boot_print_color(note, COLOR_RED);
        boot_print_color("\n", COLOR_RED);
    }

    boot_print("[INIT] GDT/TSS/IST1 (16KB), IDT (256 gates), PIC... ");
    boot_print_color("OK\n", COLOR_LIGHT_GRAY);

    boot_print("[INIT] Starting PIT system timer (100 Hz)... ");
    pit_init(100);
    boot_print_color("OK\n", COLOR_LIGHT_GRAY);

    boot_print("[INIT] Initializing keyboard driver... ");
    keyboard_init();
    boot_print_color("OK\n", COLOR_LIGHT_GRAY);

    boot_print("[INIT] Probing IDE/ATA storage channels...\n");
    ata_init();

    boot_print("[INIT] Scanning writable disks for openETDFS...\n");
    etdfs_init();
    blackbox_sync_disk_panic();
    const char *post_note = blackbox_recovery_note();
    if (post_note != NULL && post_note != note) {
        boot_print_color("[INFO] ", COLOR_LIGHT_GRAY);
        boot_print_color(post_note, COLOR_LIGHT_GRAY);
        boot_print_color("\n", COLOR_LIGHT_GRAY);
    }
    blackbox_log(BB_EV_FS_MOUNT, (uint16_t)etdfs_state(), etdfs_drive(), 0, 0);

    uint32_t prev_vec = 0;
    uint64_t prev_rip = 0;
    uint64_t prev_cr2 = 0;
    if (blackbox_had_previous_panic(&prev_vec, &prev_rip, &prev_cr2)) {
        boot_print_color("[WARN] Previous session ended in INT ", COLOR_RED);
        vp_print_hex(VP_TRACE, prev_vec, COLOR_RED);
        boot_print_color(" at RIP ", COLOR_RED);
        vp_print_hex64(VP_TRACE, prev_rip, COLOR_RED);
        if (prev_cr2 != 0) {
            boot_print_color(" CR2 ", COLOR_RED);
            vp_print_hex64(VP_TRACE, prev_cr2, COLOR_RED);
        }
        boot_print_color(" - run 'blackbox' to inspect last words.\n", COLOR_RED);
    }

    boot_print("[FB]   ");
    vp_print_dec(VP_TRACE, fb.width, COLOR_WHITE);
    boot_print("x");
    vp_print_dec(VP_TRACE, fb.height, COLOR_WHITE);
    boot_print(" (pitch=");
    vp_print_dec(VP_TRACE, fb.pitch, COLOR_WHITE);
    boot_print(", bpp=");
    vp_print_dec(VP_TRACE, fb.bpp, COLOR_WHITE);
    boot_print(")\n");

    boot_print_color("------------------------------------------------------------\n", COLOR_GRAY);
    boot_print("Boot complete. Switching to shell TTY (Ctrl+Alt+F2 returns here).\n");

    heartbeat_init();
    __asm__ volatile ("sti");

    vp_switch(VP_SHELL);
    vp_write(VP_SHELL, "openETD v" OPENETD_VERSION " (Limine x86_64)\n", COLOR_WHITE);
    heartbeat_render_now();
    shell_run();
}
