#ifndef OPENETD_TTY_H
#define OPENETD_TTY_H

#include "types.h"

#define VP_SHELL     0u
#define VP_TRACE     1u
#define VP_BOX       2u
#define VP_COUNT     3u

#define VP_MAX_LINES 512u
#define VP_LINE_LEN  128u

void vp_init(void);
void vp_switch(uint32_t id);
uint32_t vp_current(void);
uint32_t vp_scrollback(void);
void vp_write(uint32_t id, const char *s, uint32_t color);
void vp_print_dec(uint32_t id, uint32_t val, uint32_t color);
void vp_print_hex(uint32_t id, uint32_t val, uint32_t color);
void vp_print_hex64(uint32_t id, uint64_t val, uint32_t color);
void vp_record_only(uint32_t id, const char *s, uint32_t color);
void vp_write_trace(const char *s, uint32_t color);
void vp_scroll(int32_t delta_lines);
void vp_clear_active(void);
void vp_redraw_frame(void);
void vp_redraw(void);

#endif
