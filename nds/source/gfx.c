#include "gfx.h"
#include "font5x7.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void gfx_clear(uint16_t *fb, uint16_t col) {
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        fb[i] = col;
    }
}

void gfx_pixel(uint16_t *fb, int x, int y, uint16_t col) {
    if ((unsigned)x < SCREEN_W && (unsigned)y < SCREEN_H) {
        fb[y * SCREEN_W + x] = col;
    }
}

void gfx_fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (w <= 0 || h <= 0) return;
    for (int row = y; row < y + h; row++) {
        uint16_t *dst = fb + row * SCREEN_W + x;
        for (int col_i = 0; col_i < w; col_i++) {
            dst[col_i] = col;
        }
    }
}

void gfx_hline(uint16_t *fb, int x, int y, int w, uint16_t col) {
    gfx_fill_rect(fb, x, y, w, 1, col);
}

void gfx_vline(uint16_t *fb, int x, int y, int h, uint16_t col) {
    gfx_fill_rect(fb, x, y, 1, h, col);
}

void gfx_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t col) {
    gfx_hline(fb, x, y, w, col);
    gfx_hline(fb, x, y + h - 1, w, col);
    gfx_vline(fb, x, y, h, col);
    gfx_vline(fb, x + w - 1, y, h, col);
}

void gfx_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t col) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel(fb, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_thick_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t col) {
    gfx_line(fb, x0, y0, x1, y1, col);
    gfx_line(fb, x0 + 1, y0, x1 + 1, y1, col);
    gfx_line(fb, x0, y0 + 1, x1, y1 + 1, col);
}

void gfx_fill_circle(uint16_t *fb, int cx, int cy, int r, uint16_t col) {
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) {
                gfx_pixel(fb, cx + dx, cy + dy, col);
            }
        }
    }
}

// Draws an angular ring sector. Angles in degrees: 0 = right (3 o'clock), 90 = down, 180 = left, 270 = up.
void gfx_arc_ring(uint16_t *fb, int cx, int cy, int r_in, int r_out,
                  float deg_start, float deg_end, uint16_t col) {
    int r_in2 = r_in * r_in;
    int r_out2 = r_out * r_out;
    for (int dy = -r_out; dy <= r_out; dy++) {
        for (int dx = -r_out; dx <= r_out; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 < r_in2 || d2 > r_out2) continue;
            float ang = atan2f((float)dy, (float)dx) * (180.0f / (float)M_PI);
            if (ang < 0.0f) ang += 360.0f;
            // Normalize against [deg_start, deg_end] possibly wrapping past 360
            float a = ang;
            if (deg_end > 360.0f && a < deg_start) a += 360.0f;
            if (a >= deg_start && a <= deg_end) {
                gfx_pixel(fb, cx + dx, cy + dy, col);
            }
        }
    }
}

static void draw_char(uint16_t *fb, int x, int y, char c, uint16_t col, int scale) {
    if (c < 32 || c > 126) c = ' ';
    const uint8_t *glyph = FONT5X7[c - 32];
    for (int cx = 0; cx < 5; cx++) {
        uint8_t bits = glyph[cx];
        for (int cy = 0; cy < 7; cy++) {
            if (bits & (1u << cy)) {
                if (scale == 1) {
                    gfx_pixel(fb, x + cx, y + cy, col);
                } else {
                    gfx_fill_rect(fb, x + cx * scale, y + cy * scale, scale, scale, col);
                }
            }
        }
    }
}

void gfx_text(uint16_t *fb, int x, int y, const char *s, uint16_t col, int scale) {
    int adv = 6 * scale;
    while (*s) {
        draw_char(fb, x, y, *s++, col, scale);
        x += adv;
    }
}

void gfx_text_right(uint16_t *fb, int right_x, int y, const char *s, uint16_t col, int scale) {
    int len = (int)strlen(s);
    int w = len > 0 ? len * 6 * scale - scale : 0;
    gfx_text(fb, right_x - w, y, s, col, scale);
}

void gfx_text_center(uint16_t *fb, int cx, int y, const char *s, uint16_t col, int scale) {
    int len = (int)strlen(s);
    int w = len > 0 ? len * 6 * scale - scale : 0;
    gfx_text(fb, cx - w / 2, y, s, col, scale);
}

void gfx_sprite(uint16_t *fb, int x, int y, const uint16_t *data, int w, int h) {
    for (int row = 0; row < h; row++) {
        int dy = y + row;
        if ((unsigned)dy >= SCREEN_H) continue;
        for (int col_i = 0; col_i < w; col_i++) {
            int dx = x + col_i;
            if ((unsigned)dx >= SCREEN_W) continue;
            uint16_t px = data[row * w + col_i];
            if (px & 0x8000u) {
                fb[dy * SCREEN_W + dx] = px;
            }
        }
    }
}

void gfx_hbar(uint16_t *fb, int x, int y, int w, int h, float frac, uint16_t fg, uint16_t bg) {
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    gfx_fill_rect(fb, x, y, w, h, bg);
    int fw = (int)(w * frac + 0.5f);
    if (fw > 0) gfx_fill_rect(fb, x, y, fw, h, fg);
}

void gfx_seg_bar(uint16_t *fb, int x, int y, int w, int h, int segs, int lit,
                 uint16_t col_low, uint16_t col_mid, uint16_t col_hi) {
    if (segs <= 0) return;
    int gap = 2;
    int sw = (w - (segs - 1) * gap) / segs;
    if (sw < 2) sw = 2;
    for (int i = 0; i < segs; i++) {
        int sx = x + i * (sw + gap);
        uint16_t c;
        if (i < lit) {
            float p = (float)i / (float)segs;
            if (p < 0.55f) c = col_low;
            else if (p < 0.80f) c = col_mid;
            else c = col_hi;
        } else {
            float p = (float)i / (float)segs;
            if (p < 0.55f) c = COL_GREEN_DIM;
            else if (p < 0.80f) c = COL_AMBER_DIM;
            else c = COL_RED_DIM;
        }
        gfx_fill_rect(fb, sx, y, sw, h, c);
    }
}
