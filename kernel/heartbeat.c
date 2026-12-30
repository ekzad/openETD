#include "heartbeat.h"
#include "vbe.h"
#include "pit.h"
#include "ata.h"
#include "blackbox.h"
#include "tty.h"
#include "font.h"

#ifndef OPENETD_VERSION
#define OPENETD_VERSION "0.5"
#endif

static bool g_enabled = false;
static volatile uint32_t g_last_hb_ticks = 0;
static volatile bool g_due = false;

static void append_str(char *dst, size_t cap, size_t *pos, const char *s) {
    while (*s && *pos + 1u < cap) {
        dst[(*pos)++] = *s++;
    }
    dst[*pos] = '\0';
}

static void append_u32(char *dst, size_t cap, size_t *pos, uint32_t v) {
    char buf[16];
    size_t n = 0;
    if (v == 0) {
        buf[n++] = '0';
    } else {
        while (v > 0 && n < sizeof(buf)) {
            buf[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0) {
        char ch[2] = { buf[--n], '\0' };
        append_str(dst, cap, pos, ch);
    }
}

void heartbeat_init(void) {
    g_enabled = true;
    g_last_hb_ticks = pit_get_ticks();
    g_due = true;
}

void heartbeat_set_enabled(bool enabled) {
    g_enabled = enabled;
}

void heartbeat_tick(void) {
    if (!g_enabled) return;
    uint32_t now = pit_get_ticks();
    uint32_t half_sec = pit_get_hz() / 2u;
    if (half_sec == 0) half_sec = 50u;
    if ((uint32_t)(now - g_last_hb_ticks) >= half_sec) {
        g_last_hb_ticks = now;
        g_due = true;
    }
}

void heartbeat_render_now(void) {
    if (!g_enabled) return;
    uint32_t rows = vbe_rows();
    uint32_t cols = vbe_cols();
    if (rows < 2u || cols < 16u) return;

    uint8_t active = ata_active_drive();
    ata_device_t *dev = (active < ATA_MAX_DRIVES) ? ata_get_device(active) : NULL;

    char line[160];
    size_t pos = 0;
    line[0] = '\0';

    append_str(line, sizeof(line), &pos, "openETD " OPENETD_VERSION "  box");
    append_u32(line, sizeof(line), &pos, blackbox_count());
    append_str(line, sizeof(line), &pos, "  ");
    if (dev && dev->present && dev->writable) {
        char size_buf[16];
        ata_format_size(dev->total_sectors, size_buf, sizeof(size_buf));
        append_str(line, sizeof(line), &pos, ata_drive_short_name(active));
        append_str(line, sizeof(line), &pos, " ");
        append_str(line, sizeof(line), &pos, size_buf);
    } else {
        append_str(line, sizeof(line), &pos, "ata live");
    }

    uint32_t line_y = PAD_Y + (rows - 1u) * FONT_H;
    vbe_fill_rect(0, line_y - 3u, vbe_width(), 1u, COLOR_DARK_GRAY);
    vbe_fill_rect(0, line_y - 2u, vbe_width(), FONT_H + 6u, COLOR_BG);

    uint32_t draw_cols = (pos < cols) ? (uint32_t)pos : cols;
    for (uint32_t i = 0; i < draw_cols; i++) {
        vbe_draw_char(PAD_X + i * FONT_W, line_y, line[i], COLOR_GRAY, COLOR_BG);
    }
}

void heartbeat_render_if_due(void) {
    if (!g_enabled || !g_due) return;
    g_due = false;
    heartbeat_render_now();
    if (vp_current() == VP_SHELL) {
        console_toggle_cursor_blink();
    }
}
