#include "tty.h"
#include "vbe.h"
#include "heartbeat.h"

typedef struct {
    char     lines[VP_MAX_LINES][VP_LINE_LEN];
    uint32_t colors[VP_MAX_LINES];
    uint32_t head;
    uint32_t count;
    uint32_t scrollback;
} vp_buf_t;

static vp_buf_t g_vps[VP_COUNT];
static uint32_t g_active = VP_SHELL;
static int      g_redrawing = 0;

static uint32_t vp_visible_lines(void) {
    uint32_t r = vbe_rows();
    return (r > 2u) ? (r - 1u) : 1u;
}

static void vp_push_char(vp_buf_t *v, char c, uint32_t color) {
    if (c == '\r') return;

    if (v->count == 0) {
        v->lines[0][0] = '\0';
        v->colors[0] = color;
        v->head = 1u % VP_MAX_LINES;
        v->count = 1u;
    }

    uint32_t idx = (v->head + VP_MAX_LINES - 1u) % VP_MAX_LINES;

    if (c == '\n') {
        uint32_t next = v->head;
        v->lines[next][0] = '\0';
        v->colors[next] = color;
        v->head = (next + 1u) % VP_MAX_LINES;
        if (v->count < VP_MAX_LINES) v->count++;
        return;
    }

    size_t len = 0;
    while (len + 1u < VP_LINE_LEN && v->lines[idx][len] != '\0') len++;

    if (c == '\b') {
        if (len > 0) v->lines[idx][len - 1u] = '\0';
        return;
    }

    if (len + 1u < VP_LINE_LEN) {
        if (len == 0 || color == COLOR_RED) {
            v->colors[idx] = color;
        }
        v->lines[idx][len] = c;
        v->lines[idx][len + 1u] = '\0';
    }
}

void vp_init(void) {
    for (uint32_t i = 0; i < VP_COUNT; i++) {
        g_vps[i].head = 0;
        g_vps[i].count = 0;
        g_vps[i].scrollback = 0;
        g_vps[i].lines[0][0] = '\0';
        g_vps[i].colors[0] = COLOR_WHITE;
    }
    g_active = VP_SHELL;
    g_redrawing = 0;
}

void vp_switch(uint32_t id) {
    if (id >= VP_COUNT) return;
    g_active = id;
    g_vps[id].scrollback = 0;
    vp_redraw();
}

uint32_t vp_current(void) {
    return g_active;
}

uint32_t vp_scrollback(void) {
    return g_vps[g_active].scrollback;
}

void vp_write(uint32_t id, const char *s, uint32_t color) {
    if (id >= VP_COUNT || !s) return;
    vp_buf_t *v = &g_vps[id];
    for (size_t i = 0; s[i] != '\0'; i++) {
        vp_push_char(v, s[i], color);
    }
    if (id == g_active && v->scrollback == 0 && !g_redrawing) {
        console_print_color(s, color);
    }
}

void vp_print_dec(uint32_t id, uint32_t val, uint32_t color) {
    char buf[16];
    size_t n = 0;
    if (val == 0) {
        buf[n++] = '0';
    } else {
        char rev[16];
        size_t r = 0;
        while (val > 0 && r < sizeof(rev)) {
            rev[r++] = (char)('0' + (val % 10u));
            val /= 10u;
        }
        while (r > 0) buf[n++] = rev[--r];
    }
    buf[n] = '\0';
    vp_write(id, buf, color);
}

void vp_print_hex(uint32_t id, uint32_t val, uint32_t color) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[2 + i] = hex[(val >> ((7 - i) * 4)) & 0xFu];
    }
    buf[10] = '\0';
    vp_write(id, buf, color);
}

void vp_print_hex64(uint32_t id, uint64_t val, uint32_t color) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xFu];
    }
    buf[18] = '\0';
    vp_write(id, buf, color);
}

void vp_record_only(uint32_t id, const char *s, uint32_t color) {
    if (id >= VP_COUNT || !s) return;
    vp_buf_t *v = &g_vps[id];
    for (size_t i = 0; s[i] != '\0'; i++) {
        vp_push_char(v, s[i], color);
    }
}

void vp_write_trace(const char *s, uint32_t color) {
    vp_write(VP_TRACE, s, color);
}

void vp_scroll(int32_t delta_lines) {
    vp_buf_t *v = &g_vps[g_active];
    uint32_t vis = vp_visible_lines();
    int64_t max_sb = (v->count > vis) ? (int64_t)(v->count - vis) : 0;
    int64_t next = (int64_t)v->scrollback + (int64_t)delta_lines;
    if (next < 0) next = 0;
    if (next > max_sb) next = max_sb;
    if ((uint32_t)next == v->scrollback) return;
    v->scrollback = (uint32_t)next;
    vp_redraw();
}

void vp_clear_active(void) {
    vp_buf_t *v = &g_vps[g_active];
    v->head = 0;
    v->count = 0;
    v->scrollback = 0;
    v->lines[0][0] = '\0';
    console_soft_clear();
    heartbeat_render_now();
}

void vp_redraw_frame(void) {
    console_clear();
    heartbeat_render_now();
}

void vp_redraw(void) {
    if (g_redrawing) return;
    g_redrawing = 1;

    vp_buf_t *v = &g_vps[g_active];
    uint32_t vis = vp_visible_lines();

    console_begin_batch();
    console_soft_clear();

    uint32_t total = v->count;
    uint32_t end = (total > v->scrollback) ? (total - v->scrollback) : 0;
    uint32_t start = (end > vis) ? (end - vis) : 0;
    uint32_t base = (v->head + VP_MAX_LINES - total) % VP_MAX_LINES;

    for (uint32_t i = start; i < end; i++) {
        uint32_t idx = (base + i) % VP_MAX_LINES;
        console_print_color(v->lines[idx], v->colors[idx]);
        if (i + 1u < end) {
            console_print_color("\n", v->colors[idx]);
        }
    }

    console_end_batch();
    heartbeat_render_now();
    g_redrawing = 0;
}
