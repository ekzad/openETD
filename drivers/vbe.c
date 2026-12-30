#include "vbe.h"
#include "string.h"

#define VBE_MAX_COLS 256u
#define VBE_MAX_ROWS 96u

typedef struct {
    char     ch;
    uint32_t fg;
} fb_cell_t;

static openetd_fb_t g_fb;
static uint32_t cursor_x = 0;
static uint32_t cursor_y = 0;
static uint32_t scroll_top_row = 0;
static uint32_t bottom_reserve = 0;
static uint32_t cols = 1;
static uint32_t rows = 1;

static uint32_t cell_cols = 1;
static uint32_t cell_rows = 1;
static fb_cell_t cur_cells[VBE_MAX_ROWS][VBE_MAX_COLS];
static fb_cell_t shown_cells[VBE_MAX_ROWS][VBE_MAX_COLS];
static bool g_cache_valid = false;
static bool g_use_cache = false;
static uint32_t g_batch_depth = 0;
static bool g_cursor_drawn = false;
static bool g_cursor_solid = true;
static uint32_t g_drawn_cx = 0;
static uint32_t g_drawn_cy = 0;

static uint32_t pack_0xRRGGBB(uint32_t color) {
    uint8_t r = (uint8_t)((color >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((color >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(color & 0xFFu);
    return openetd_fb_pack_rgb(&g_fb, r, g, b);
}

static uint32_t usable_rows(void) {
    return (rows > bottom_reserve) ? (rows - bottom_reserve) : rows;
}

static void reset_cur_cells(uint32_t from_row, uint32_t to_row) {
    if (to_row > cell_rows) to_row = cell_rows;
    for (uint32_t r = from_row; r < to_row; r++) {
        for (uint32_t c = 0; c < cell_cols; c++) {
            cur_cells[r][c].ch = ' ';
            cur_cells[r][c].fg = COLOR_BG;
        }
    }
}

static void invalidate_shown_cells(void) {
    for (uint32_t r = 0; r < cell_rows; r++) {
        for (uint32_t c = 0; c < cell_cols; c++) {
            shown_cells[r][c].ch = '\0';
            shown_cells[r][c].fg = 0xFFFFFFFFu;
        }
    }
}

static void draw_cursor_at(uint32_t cx, uint32_t cy, uint32_t style) {
    if (cx >= cols || cy >= rows) return;
    uint32_t px = PAD_X + cx * FONT_W;
    uint32_t py = PAD_Y + cy * FONT_H;
    if (style == 0u) {
        if (g_use_cache && cy < cell_rows && cx < cell_cols) {
            fb_cell_t cell = shown_cells[cy][cx];
            if (cell.ch != ' ' && cell.ch != '\0') {
                vbe_draw_char(px, py, cell.ch, cell.fg, COLOR_BG);
                return;
            }
        }
        vbe_fill_rect(px, py, FONT_W, FONT_H, COLOR_BG);
    } else if (style == 1u) {
        if (g_use_cache && cy < cell_rows && cx < cell_cols &&
            shown_cells[cy][cx].ch != ' ' && shown_cells[cy][cx].ch != '\0') {
            vbe_draw_char(px, py, shown_cells[cy][cx].ch, COLOR_BG, COLOR_WHITE);
        } else {
            vbe_fill_rect(px, py, FONT_W, FONT_H, COLOR_BG);
            vbe_fill_rect(px, py + 1u, FONT_W, (FONT_H > 2u) ? (FONT_H - 2u) : FONT_H, COLOR_WHITE);
        }
    } else {
        if (g_use_cache && cy < cell_rows && cx < cell_cols &&
            shown_cells[cy][cx].ch != ' ' && shown_cells[cy][cx].ch != '\0') {
            vbe_draw_char(px, py, shown_cells[cy][cx].ch, shown_cells[cy][cx].fg, COLOR_BG);
        } else {
            vbe_fill_rect(px, py, FONT_W, FONT_H, COLOR_BG);
        }
        uint32_t bh = (FONT_H > 2u) ? (FONT_H - 2u) : FONT_H;
        vbe_fill_rect(px, py + 1u, FONT_W, 1u, COLOR_GRAY);
        vbe_fill_rect(px, py + bh, FONT_W, 1u, COLOR_GRAY);
        vbe_fill_rect(px, py + 1u, 1u, bh, COLOR_GRAY);
        vbe_fill_rect(px + FONT_W - 1u, py + 1u, 1u, bh, COLOR_GRAY);
    }
}

static void hide_cursor(void) {
    if (!g_cursor_drawn) return;
    draw_cursor_at(g_drawn_cx, g_drawn_cy, 0u);
    g_cursor_drawn = false;
}

static void show_cursor(void) {
    if (g_cursor_drawn && g_drawn_cx == cursor_x && g_drawn_cy == cursor_y && g_cursor_solid) return;
    hide_cursor();
    g_cursor_solid = true;
    g_drawn_cx = cursor_x;
    g_drawn_cy = cursor_y;
    draw_cursor_at(g_drawn_cx, g_drawn_cy, 1u);
    g_cursor_drawn = true;
}

void console_toggle_cursor_blink(void) {
    if (g_batch_depth > 0 || !g_cursor_drawn) return;
    g_cursor_solid = !g_cursor_solid;
    draw_cursor_at(g_drawn_cx, g_drawn_cy, g_cursor_solid ? 1u : 2u);
}

static void flush_cells(void) {
    if (!g_use_cache || g_fb.address == 0) return;

    uint32_t lim = usable_rows();
    if (lim > cell_rows) lim = cell_rows;
    uint32_t draw_c = (cols < cell_cols) ? cols : cell_cols;

    if (!g_cache_valid) {
        invalidate_shown_cells();
        g_cache_valid = true;
    }

    hide_cursor();

    for (uint32_t r = scroll_top_row; r < lim; r++) {
        uint32_t py = PAD_Y + r * FONT_H;
        for (uint32_t c = 0; c < draw_c; c++) {
            fb_cell_t want = cur_cells[r][c];
            fb_cell_t have = shown_cells[r][c];
            if (want.ch == have.ch && want.fg == have.fg) continue;

            uint32_t px = PAD_X + c * FONT_W;
            if (want.ch == ' ') {
                vbe_fill_rect(px, py, FONT_W, FONT_H, COLOR_BG);
            } else {
                vbe_draw_char(px, py, want.ch, want.fg, COLOR_BG);
            }
            shown_cells[r][c] = want;
        }
    }

    show_cursor();
}

void vbe_init(const openetd_fb_t *fb) {
    if (!fb || fb->address == 0) return;
    g_fb = *fb;
    cols = (g_fb.width > PAD_X * 2u) ? (g_fb.width - PAD_X * 2u) / FONT_W : 1u;
    rows = (g_fb.height > PAD_Y * 2u) ? (g_fb.height - PAD_Y * 2u) / FONT_H : 1u;
    cell_cols = (cols <= VBE_MAX_COLS) ? cols : VBE_MAX_COLS;
    cell_rows = (rows <= VBE_MAX_ROWS) ? rows : VBE_MAX_ROWS;
    g_use_cache = (cols <= VBE_MAX_COLS && rows <= VBE_MAX_ROWS);
    cursor_x = 0;
    cursor_y = 0;
    scroll_top_row = 0;
    bottom_reserve = 0;
    g_batch_depth = 0;
    g_cursor_drawn = false;
    g_cache_valid = false;
    reset_cur_cells(0, cell_rows);
    invalidate_shown_cells();
}

uint32_t vbe_width(void)  { return g_fb.width; }
uint32_t vbe_height(void) { return g_fb.height; }
uint32_t vbe_cols(void)   { return cols; }
uint32_t vbe_rows(void)   { return rows; }

void vbe_putpixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= g_fb.width || y >= g_fb.height || g_fb.address == 0) return;

    uint8_t *row = (uint8_t *)(uintptr_t)g_fb.address + ((size_t)y * g_fb.pitch);
    uint32_t packed = pack_0xRRGGBB(color);

    if (g_fb.bpp == 32) {
        *(uint32_t *)(row + ((size_t)x * 4u)) = packed;
    } else if (g_fb.bpp == 24) {
        uint8_t *p = row + ((size_t)x * 3u);
        p[0] = (uint8_t)(packed & 0xFFu);
        p[1] = (uint8_t)((packed >> 8) & 0xFFu);
        p[2] = (uint8_t)((packed >> 16) & 0xFFu);
    } else if (g_fb.bpp == 16) {
        *(uint16_t *)(row + ((size_t)x * 2u)) = (uint16_t)packed;
    }
}

void vbe_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (g_fb.address == 0 || x >= g_fb.width || y >= g_fb.height || w == 0 || h == 0) return;
    uint32_t bpp_bytes = g_fb.bpp / 8u;
    if (bpp_bytes < 2 || bpp_bytes > 4) return;
    uint32_t max_w = g_fb.width - x;
    uint32_t max_h = g_fb.height - y;
    if (w > max_w) w = max_w;
    if (h > max_h) h = max_h;
    uint32_t packed = pack_0xRRGGBB(color);

    for (uint32_t dy = 0; dy < h; dy++) {
        uint8_t *row = (uint8_t *)(uintptr_t)g_fb.address +
                       ((size_t)(y + dy) * g_fb.pitch) +
                       ((size_t)x * bpp_bytes);
        if (bpp_bytes == 4) {
            uint32_t *p32 = (uint32_t *)row;
            for (uint32_t dx = 0; dx < w; dx++) {
                p32[dx] = packed;
            }
        } else if (bpp_bytes == 2) {
            uint16_t *p16 = (uint16_t *)row;
            uint16_t v16 = (uint16_t)packed;
            for (uint32_t dx = 0; dx < w; dx++) {
                p16[dx] = v16;
            }
        } else {
            for (uint32_t dx = 0; dx < w; dx++) {
                row[0] = (uint8_t)(packed & 0xFFu);
                row[1] = (uint8_t)((packed >> 8) & 0xFFu);
                row[2] = (uint8_t)((packed >> 16) & 0xFFu);
                row += 3;
            }
        }
    }
}

void vbe_clear(uint32_t color) {
    vbe_fill_rect(0, 0, g_fb.width, g_fb.height, color);
}

void vbe_draw_char(uint32_t x, uint32_t y, char c, uint32_t fg, uint32_t bg) {
    if (g_fb.address == 0 || x >= g_fb.width || y >= g_fb.height) return;
    uint32_t bpp_bytes = g_fb.bpp / 8u;
    if (bpp_bytes < 2 || bpp_bytes > 4) return;
    if (c < 32 || c > 126) c = '?';

    uint32_t fg_p = pack_0xRRGGBB(fg);
    uint32_t bg_p = pack_0xRRGGBB(bg);
    const uint8_t *glyph = openetd_font8x16[(uint8_t)c - 32u];
    uint32_t max_rows = g_fb.height - y;
    uint32_t max_cols = g_fb.width - x;
    if (max_rows > FONT_H) max_rows = FONT_H;
    if (max_cols > FONT_W) max_cols = FONT_W;

    for (uint32_t row = 0; row < max_rows; row++) {
        uint8_t bits = glyph[row];
        uint8_t *dst = (uint8_t *)(uintptr_t)g_fb.address +
                       ((size_t)(y + row) * g_fb.pitch) +
                       ((size_t)x * bpp_bytes);
        if (bpp_bytes == 4) {
            uint32_t *p32 = (uint32_t *)dst;
            for (uint32_t col = 0; col < max_cols; col++) {
                p32[col] = (bits & (0x80u >> col)) ? fg_p : bg_p;
            }
        } else if (bpp_bytes == 2) {
            uint16_t *p16 = (uint16_t *)dst;
            uint16_t fg16 = (uint16_t)fg_p;
            uint16_t bg16 = (uint16_t)bg_p;
            for (uint32_t col = 0; col < max_cols; col++) {
                p16[col] = (bits & (0x80u >> col)) ? fg16 : bg16;
            }
        } else {
            for (uint32_t col = 0; col < max_cols; col++) {
                uint32_t p = (bits & (0x80u >> col)) ? fg_p : bg_p;
                dst[0] = (uint8_t)(p & 0xFFu);
                dst[1] = (uint8_t)((p >> 8) & 0xFFu);
                dst[2] = (uint8_t)((p >> 16) & 0xFFu);
                dst += 3;
            }
        }
    }
}

static void console_scroll_cells(void) {
    uint32_t lim = usable_rows();
    if (lim <= scroll_top_row + 1u) return;

    if (g_use_cache) {
        uint32_t move_rows = lim - scroll_top_row - 1u;
        memmove(&cur_cells[scroll_top_row][0],
                &cur_cells[scroll_top_row + 1u][0],
                (size_t)move_rows * sizeof(cur_cells[0]));
        reset_cur_cells(lim - 1u, lim);
        return;
    }

    if (g_fb.address == 0) return;
    uint32_t end_y = PAD_Y + lim * FONT_H;
    if (end_y > g_fb.height) return;
    size_t line_bytes = (size_t)FONT_H * g_fb.pitch;
    uint8_t *base = (uint8_t *)(uintptr_t)g_fb.address +
                    ((size_t)(PAD_Y + scroll_top_row * FONT_H) * g_fb.pitch);
    size_t move_lines = (size_t)(lim - scroll_top_row - 1u);
    memmove(base, base + line_bytes, move_lines * line_bytes);
    vbe_fill_rect(PAD_X, PAD_Y + (lim - 1u) * FONT_H, cols * FONT_W, FONT_H, COLOR_BG);
}

void console_init(void) {
    scroll_top_row = 0;
    bottom_reserve = 0;
    g_batch_depth = 0;
    console_clear();
}

void console_clear(void) {
    vbe_clear(COLOR_BG);
    cursor_x = 0;
    cursor_y = scroll_top_row;
    reset_cur_cells(0, cell_rows);
    for (uint32_t r = 0; r < cell_rows; r++) {
        for (uint32_t c = 0; c < cell_cols; c++) {
            shown_cells[r][c].ch = ' ';
            shown_cells[r][c].fg = COLOR_BG;
        }
    }
    g_cache_valid = true;
    g_cursor_drawn = false;
    if (g_batch_depth == 0) {
        show_cursor();
    }
}

void console_soft_clear(void) {
    if (!g_use_cache) {
        console_clear();
        return;
    }
    cursor_x = 0;
    cursor_y = scroll_top_row;
    reset_cur_cells(scroll_top_row, usable_rows());
    if (g_batch_depth == 0) {
        flush_cells();
    }
}

void console_begin_batch(void) {
    g_batch_depth++;
}

void console_end_batch(void) {
    if (g_batch_depth == 0) return;
    g_batch_depth--;
    if (g_batch_depth == 0) {
        if (g_use_cache) {
            flush_cells();
        } else {
            show_cursor();
        }
    }
}

void console_set_cursor(uint32_t col, uint32_t row) {
    hide_cursor();
    cursor_x = (col < cols) ? col : cols - 1u;
    cursor_y = (row < rows) ? row : rows - 1u;
}

void console_set_scroll_top(uint32_t row) {
    scroll_top_row = (rows > 2u && row < rows - 1u) ? row : 0u;
}

void console_set_bottom_reserve(uint32_t rows_reserved) {
    bottom_reserve = (rows > 2u && rows_reserved < rows - 1u) ? rows_reserved : 0u;
}

static void console_putchar_inner(char c, uint32_t fg) {
    if (c == '\r') return;

    if (c == '\n') {
        cursor_x = 0;
        cursor_y++;
    } else if (c == '\b') {
        if (cursor_x > 0) {
            cursor_x--;
            if (g_use_cache) {
                cur_cells[cursor_y][cursor_x].ch = ' ';
                cur_cells[cursor_y][cursor_x].fg = COLOR_BG;
            } else {
                uint32_t px = PAD_X + cursor_x * FONT_W;
                uint32_t py = PAD_Y + cursor_y * FONT_H;
                vbe_draw_char(px, py, ' ', fg, COLOR_BG);
            }
        }
    } else if (c == '\t') {
        cursor_x = (cursor_x + 4u) & ~3u;
    } else {
        if (g_use_cache) {
            cur_cells[cursor_y][cursor_x].ch = (c >= 32 && c <= 126) ? c : '?';
            cur_cells[cursor_y][cursor_x].fg = fg;
        } else {
            uint32_t px = PAD_X + cursor_x * FONT_W;
            uint32_t py = PAD_Y + cursor_y * FONT_H;
            vbe_draw_char(px, py, c, fg, COLOR_BG);
        }
        cursor_x++;
    }

    if (cursor_x >= cols) {
        cursor_x = 0;
        cursor_y++;
    }

    uint32_t lim = usable_rows();
    if (cursor_y >= lim) {
        console_scroll_cells();
        cursor_y = lim - 1u;
    }
}

void console_putchar(char c) {
    console_begin_batch();
    if (!g_use_cache) hide_cursor();
    console_putchar_inner(c, COLOR_WHITE);
    console_end_batch();
}

void console_print(const char *str) {
    console_print_color(str, COLOR_WHITE);
}

void console_print_color(const char *str, uint32_t color) {
    if (!str || *str == '\0') return;
    console_begin_batch();
    if (!g_use_cache) hide_cursor();
    while (*str) {
        console_putchar_inner(*str++, color);
    }
    console_end_batch();
}

void console_print_bg(const char *str, uint32_t fg, uint32_t bg) {
    if (!str) return;
    hide_cursor();
    while (*str && cursor_x < cols) {
        uint32_t px = PAD_X + cursor_x * FONT_W;
        uint32_t py = PAD_Y + cursor_y * FONT_H;
        vbe_draw_char(px, py, *str++, fg, bg);
        if (g_use_cache && cursor_y < cell_rows && cursor_x < cell_cols) {
            shown_cells[cursor_y][cursor_x].ch = '\0';
        }
        cursor_x++;
    }
}

void console_print_hex(uint32_t val) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[2 + i] = hex[(val >> ((7 - i) * 4)) & 0xFu];
    }
    buf[10] = '\0';
    console_print(buf);
}

void console_print_hex64(uint64_t val) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xFu];
    }
    buf[18] = '\0';
    console_print(buf);
}

void console_print_dec(uint32_t val) {
    char buf[16];
    int n = 0;
    if (val == 0) {
        buf[n++] = '0';
    } else {
        char rev[16];
        int r = 0;
        while (val > 0 && r < (int)sizeof(rev)) {
            rev[r++] = (char)('0' + (val % 10u));
            val /= 10u;
        }
        while (r > 0) buf[n++] = rev[--r];
    }
    buf[n] = '\0';
    console_print(buf);
}

const openetd_fb_t *vbe_get_fb(void) {
    return &g_fb;
}

void fb_fill_red(const openetd_fb_t *fb) {
    if (!fb || !fb->address || fb->width == 0 || fb->height == 0) return;

    g_use_cache = false;
    g_cache_valid = false;
    g_batch_depth = 0;
    g_cursor_drawn = false;

    uint32_t red = openetd_fb_pack_rgb(fb, 0xCC, 0x00, 0x00);
    uint32_t bpp_bytes = fb->bpp / 8u;
    if (bpp_bytes < 2 || bpp_bytes > 4) return;

    uint8_t *base = (uint8_t *)(uintptr_t)fb->address;
    for (uint32_t y = 0; y < fb->height; y++) {
        uint8_t *row = base + (size_t)y * fb->pitch;
        if (bpp_bytes == 4) {
            uint32_t *p32 = (uint32_t *)row;
            for (uint32_t x = 0; x < fb->width; x++) p32[x] = red;
        } else if (bpp_bytes == 2) {
            uint16_t *p16 = (uint16_t *)row;
            uint16_t r16 = (uint16_t)red;
            for (uint32_t x = 0; x < fb->width; x++) p16[x] = r16;
        } else {
            for (uint32_t x = 0; x < fb->width; x++) {
                row[0] = (uint8_t)(red & 0xFFu);
                row[1] = (uint8_t)((red >> 8) & 0xFFu);
                row[2] = (uint8_t)((red >> 16) & 0xFFu);
                row += 3;
            }
        }
    }
}
