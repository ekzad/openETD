#ifndef OPENETD_VBE_H
#define OPENETD_VBE_H

#include "types.h"
#include "fb.h"
#include "font.h"

#define COLOR_BG         0x00101216u
#define COLOR_WHITE      0x00FFFFFFu
#define COLOR_LIGHT_GRAY 0x00CCCCCCu
#define COLOR_GRAY       0x00888888u
#define COLOR_DARK_GRAY  0x002A2E37u
#define COLOR_RED        0x00FF3B30u

#define PAD_X  12u
#define PAD_Y  12u

void vbe_init(const openetd_fb_t *fb);
uint32_t vbe_width(void);
uint32_t vbe_height(void);
uint32_t vbe_cols(void);
uint32_t vbe_rows(void);

void vbe_clear(uint32_t color);
void vbe_putpixel(uint32_t x, uint32_t y, uint32_t color);
void vbe_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void vbe_draw_char(uint32_t x, uint32_t y, char c, uint32_t fg, uint32_t bg);

void console_init(void);
void console_clear(void);
void console_soft_clear(void);
void console_begin_batch(void);
void console_end_batch(void);
void console_set_cursor(uint32_t col, uint32_t row);
void console_set_scroll_top(uint32_t row);
void console_set_bottom_reserve(uint32_t rows_reserved);
void console_toggle_cursor_blink(void);
void console_putchar(char c);
void console_print(const char *str);
void console_print_color(const char *str, uint32_t color);
void console_print_bg(const char *str, uint32_t fg, uint32_t bg);
void console_print_hex(uint32_t val);
void console_print_hex64(uint64_t val);
void console_print_dec(uint32_t val);
void fb_fill_red(const openetd_fb_t *fb);
const openetd_fb_t *vbe_get_fb(void);

#endif
