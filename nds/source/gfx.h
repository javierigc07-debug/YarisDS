#pragma once
#include <stdint.h>

#define SCREEN_W 256
#define SCREEN_H 192

// Nintendo DS 15-bit RGB555 color helper (bit 15 = alpha/opaque)
#define RGB555(r, g, b) ((uint16_t)(0x8000u | (((uint16_t)((b) >> 3) & 31u) << 10) | \
                                              (((uint16_t)((g) >> 3) & 31u) << 5)  | \
                                              ((uint16_t)((r) >> 3) & 31u)))

// YarisDS JDM Dark Motorsport Palette
#define COL_BG         RGB555(8, 10, 14)
#define COL_CARD       RGB555(18, 22, 30)
#define COL_CARD_DARK  RGB555(13, 16, 22)
#define COL_BORDER     RGB555(52, 62, 78)
#define COL_BORDER_HI  RGB555(40, 180, 235)
#define COL_WHITE      RGB555(245, 248, 255)
#define COL_MUTED      RGB555(138, 150, 168)
#define COL_DIM        RGB555(44, 50, 62)

#define COL_CYAN       RGB555(40, 195, 245)
#define COL_BLUE       RGB555(45, 130, 245)
#define COL_GREEN      RGB555(52, 225, 110)
#define COL_GREEN_DIM  RGB555(16, 60, 32)
#define COL_YELLOW     RGB555(250, 200, 45)
#define COL_AMBER      RGB555(250, 150, 35)
#define COL_AMBER_DIM  RGB555(68, 42, 12)
#define COL_RED        RGB555(245, 58, 58)
#define COL_RED_DIM    RGB555(72, 18, 18)
#define COL_ORANGE     RGB555(255, 105, 35)

void gfx_clear(uint16_t *fb, uint16_t col);
void gfx_pixel(uint16_t *fb, int x, int y, uint16_t col);
void gfx_fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t col);
void gfx_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t col);
void gfx_hline(uint16_t *fb, int x, int y, int w, uint16_t col);
void gfx_vline(uint16_t *fb, int x, int y, int h, uint16_t col);
void gfx_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t col);
void gfx_thick_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t col);
void gfx_fill_circle(uint16_t *fb, int cx, int cy, int r, uint16_t col);
void gfx_arc_ring(uint16_t *fb, int cx, int cy, int r_in, int r_out,
                  float deg_start, float deg_end, uint16_t col);

void gfx_text(uint16_t *fb, int x, int y, const char *s, uint16_t col, int scale);
void gfx_text_right(uint16_t *fb, int right_x, int y, const char *s, uint16_t col, int scale);
void gfx_text_center(uint16_t *fb, int cx, int y, const char *s, uint16_t col, int scale);
void gfx_sprite(uint16_t *fb, int x, int y, const uint16_t *data, int w, int h);
void gfx_hbar(uint16_t *fb, int x, int y, int w, int h, float frac, uint16_t fg, uint16_t bg);
void gfx_seg_bar(uint16_t *fb, int x, int y, int w, int h, int segs, int lit,
                 uint16_t col_low, uint16_t col_mid, uint16_t col_hi);
