#include "keyboard.h"
#include "idt.h"
#include "tty.h"
#include "heartbeat.h"

#define KBD_BUF_SIZE 128u

static volatile char    kbd_buffer[KBD_BUF_SIZE];
static volatile uint8_t kbd_head = 0;
static volatile uint8_t kbd_tail = 0;
static volatile uint8_t pending_vp = 0xFFu;
static volatile int32_t pending_scroll = 0;

static bool shift_pressed = false;
static bool ctrl_pressed  = false;
static bool alt_pressed   = false;
static bool caps_lock     = false;
static bool e0_prefix     = false;

static const char scancode_map[128] = {
    0,  27, '1','2','3','4','5','6','7','8','9','0','-','=','\b',
    '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
    0,  'a','s','d','f','g','h','j','k','l',';','\'','`',
    0,  '\\','z','x','c','v','b','n','m',',','.','/', 0,
    '*', 0, ' ', 0
};

static const char scancode_shift_map[128] = {
    0,  27, '!','@','#','$','%','^','&','*','(',')','_','+','\b',
    '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',
    0,  'A','S','D','F','G','H','J','K','L',':','"','~',
    0,  '|','Z','X','C','V','B','N','M','<','>','?', 0,
    '*', 0, ' ', 0
};

static void keyboard_callback(registers_t *regs) {
    (void)regs;
    uint8_t sc = inb(0x60);

    if (sc == 0x00u || sc == 0xFFu) {
        e0_prefix = false;
        shift_pressed = false;
        ctrl_pressed = false;
        alt_pressed = false;
        return;
    }
    if (sc == 0xAAu && e0_prefix) {
        e0_prefix = false;
        return;
    }
    if (sc == 0xFAu || sc == 0xFEu) {
        return;
    }
    if (sc == 0xE0u) {
        e0_prefix = true;
        return;
    }

    if (e0_prefix) {
        e0_prefix = false;
        if (sc == 0x1Du) { ctrl_pressed = true;  return; }
        if (sc == 0x9Du) { ctrl_pressed = false; return; }
        if (sc == 0x38u) { alt_pressed = true;   return; }
        if (sc == 0xB8u) { alt_pressed = false;  return; }
        if (sc == 0x49u) { pending_scroll += 8;  return; }
        if (sc == 0x51u) { pending_scroll -= 8;  return; }
        return;
    }

    if (sc == 0x2Au || sc == 0x36u) { shift_pressed = true;  return; }
    if (sc == 0xAAu || sc == 0xB6u) { shift_pressed = false; return; }
    if (sc == 0x1Du)                { ctrl_pressed = true;   return; }
    if (sc == 0x9Du)                { ctrl_pressed = false;  return; }
    if (sc == 0x38u)                { alt_pressed = true;    return; }
    if (sc == 0xB8u)                { alt_pressed = false;   return; }
    if (sc == 0x3Au)                { caps_lock = !caps_lock; return; }

    if (sc & 0x80u) return;

    if (ctrl_pressed && alt_pressed) {
        if (sc == 0x3Bu) { pending_vp = VP_SHELL; return; }
        if (sc == 0x3Cu) { pending_vp = VP_TRACE; return; }
        if (sc == 0x3Du) { pending_vp = VP_BOX;   return; }
    }

    if (sc >= 128u) return;
    char c = shift_pressed ? scancode_shift_map[sc] : scancode_map[sc];
    if (caps_lock) {
        if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
        else if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    }
    if (c != 0) {
        uint8_t next = (uint8_t)((kbd_head + 1u) % KBD_BUF_SIZE);
        if (next != kbd_tail) {
            kbd_buffer[kbd_head] = c;
            kbd_head = next;
        }
    }
}

void keyboard_init(void) {
    for (uint32_t i = 0; i < 64u; i++) {
        uint8_t status = inb(0x64);
        if (status == 0xFFu || !(status & 1u)) break;
        (void)inb(0x60);
    }
    register_interrupt_handler(33, keyboard_callback);
}

char keyboard_getchar(void) {
    for (;;) {
        __asm__ volatile ("cli");
        uint8_t vp = pending_vp;
        if (vp != 0xFFu) pending_vp = 0xFFu;
        int32_t scroll = pending_scroll;
        if (scroll != 0) pending_scroll = 0;

        if (vp != 0xFFu || scroll != 0) {
            __asm__ volatile ("sti");
            if (vp != 0xFFu) vp_switch(vp);
            if (scroll != 0) vp_scroll(scroll);
            continue;
        }

        if (kbd_head != kbd_tail) {
            char c = kbd_buffer[kbd_tail];
            kbd_tail = (uint8_t)((kbd_tail + 1u) % KBD_BUF_SIZE);
            __asm__ volatile ("sti");
            return c;
        }

        heartbeat_render_if_due();
        __asm__ volatile ("sti; hlt");
    }
}
