#include "minimap.h"
#include "gfx.h"
#include "valencia_map.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// NFS: Most Wanted palette (RGB555)
#define COL_MAP_BG      RGB555(13, 17, 22)
#define COL_MAP_RING    RGB555(24, 32, 42)
#define COL_MAP_GOLD    RGB555(232, 168, 40)
#define COL_MAP_GOLD_HI RGB555(250, 200, 76)
#define COL_MAP_CASING  RGB555(6, 8, 11)
#define COL_MAP_PRIMARY RGB555(212, 221, 232)
#define COL_MAP_SEC     RGB555(96, 112, 132)
#define COL_MAP_RES     RGB555(44, 54, 66)
#define COL_MAP_HUD_BG  RGB555(12, 15, 20)

// Viewport bounds on bottom screen (256x192)
#define MAP_X0 4
#define MAP_Y0 32
#define MAP_W  248
#define MAP_H  156
#define MAP_X1 (MAP_X0 + MAP_W - 1)
#define MAP_Y1 (MAP_Y0 + MAP_H - 1)
#define MAP_CX (MAP_X0 + MAP_W / 2)
#define MAP_CY (MAP_Y0 + 94) // Slightly below center like NFS Most Wanted

// Precomputed Q12 sin/cos table for 256 heading angles (0 = North, 64 = East)
static int16_t s_sin_q12[256];
static int16_t s_cos_q12[256];
static bool s_lut_ready = false;

// Demo route state (real road-snapped Valencia loop)
static int   s_demo_seg = 0;
static float s_demo_seg_dist = 0.0f;

// Smooth 60 FPS live GPS interpolation state
static float s_live_x = 0.0f;
static float s_live_y = 0.0f;
static bool  s_live_init = false;

// Deduplication stamp for roads spanning multiple grid cells (zero memset per frame)
static uint16_t s_road_stamp[VMAP_ROAD_COUNT];
static uint16_t s_cur_stamp = 1;

typedef struct {
    const char *name;
    int16_t x;
    int16_t y;
} ZoneLabel;

static const ZoneLabel VALENCIA_ZONES[] = {
    { "AV. BOLIVAR",      -440,  -940 },
    { "EL VINEDO",        -570,   498 },
    { "PREBO",           -1550,   350 },
    { "GUAPARO",          -820,  2710 },
    { "NAGUANAGUA",      -1050,  4200 },
    { "BARBULA / UC",     -800,  7800 },
    { "MANONGO",           330,  3600 },
    { "EL TRIGAL",         630,  2600 },
    { "AUTOPISTA ESTE",    900,  1220 },
    { "SAN DIEGO",        3400,  3600 },
    { "SAN DIEGO NORTE",  3600,  7000 },
    { "SAN BLAS",          740,  -160 },
    { "CENTRO",           -350, -1450 },
    { "AV. CEDENO",        160,  -830 },
    { "ZONA IND.",        1800, -3900 },
    { "FLOR AMARILLO",    2800, -6800 },
    { "LOS GUAYOS",       6500, -1600 },
    { "TOCUYITO",        -7200, -6600 },
};

static const char *nearest_zone(int16_t x, int16_t y) {
    const char *best = "VALENCIA";
    int32_t best_d = 0x7FFFFFFF;
    int n = (int)(sizeof(VALENCIA_ZONES) / sizeof(VALENCIA_ZONES[0]));
    for (int i = 0; i < n; i++) {
        int32_t dx = (int32_t)VALENCIA_ZONES[i].x - x;
        int32_t dy = (int32_t)VALENCIA_ZONES[i].y - y;
        int32_t d = dx * dx + dy * dy;
        if (d < best_d) {
            best_d = d;
            best = VALENCIA_ZONES[i].name;
        }
    }
    return best;
}

static void init_luts(void) {
    if (s_lut_ready) return;
    for (int i = 0; i < 256; i++) {
        float rad = (float)i * (2.0f * (float)M_PI / 256.0f);
        s_sin_q12[i] = (int16_t)lroundf(sinf(rad) * 4096.0f);
        s_cos_q12[i] = (int16_t)lroundf(cosf(rad) * 4096.0f);
    }
    s_lut_ready = true;
}

void minimap_init(AppState *st) {
    init_luts();
    st->map_x_m = VMAP_DEMO_ROUTE[0];
    st->map_y_m = VMAP_DEMO_ROUTE[1];
    st->map_heading_deg10 = 0;
    st->map_zoom_q12 = 620;       // ~0.15 px/m
    st->map_manual_zoom_q12 = 620;
    st->map_auto_zoom = true;
    st->map_heading_up = true;
    s_demo_seg = 0;
    s_demo_seg_dist = 0.0f;
}

void minimap_zoom_in(AppState *st) {
    st->map_auto_zoom = false;
    int32_t z = (st->map_zoom_q12 * 5) / 4;
    if (z > 1400) z = 1400;
    st->map_manual_zoom_q12 = (int16_t)z;
}

void minimap_zoom_out(AppState *st) {
    st->map_auto_zoom = false;
    int32_t z = (st->map_zoom_q12 * 4) / 5;
    if (z < 220) z = 220;
    st->map_manual_zoom_q12 = (int16_t)z;
}

void minimap_update(AppState *st) {
    if (st->demo_mode) {
        // Advance along the real road-snapped Valencia demo route
        int n = VMAP_DEMO_COUNT;
        if (n >= 2) {
            float step_m = ((float)st->pkt.speed_kmh / 3.6f) * 0.035f;
            if (step_m < 0.4f) step_m = 0.4f;
            s_demo_seg_dist += step_m;

            for (int guard = 0; guard < 8; guard++) {
                int i0 = s_demo_seg % n;
                int i1 = (s_demo_seg + 1) % n;
                float x0 = (float)VMAP_DEMO_ROUTE[i0 * 2];
                float y0 = (float)VMAP_DEMO_ROUTE[i0 * 2 + 1];
                float x1 = (float)VMAP_DEMO_ROUTE[i1 * 2];
                float y1 = (float)VMAP_DEMO_ROUTE[i1 * 2 + 1];
                float dx = x1 - x0;
                float dy = y1 - y0;
                float len = sqrtf(dx * dx + dy * dy);
                if (len < 1.0f || s_demo_seg_dist >= len) {
                    s_demo_seg_dist -= len;
                    if (s_demo_seg_dist < 0.0f) s_demo_seg_dist = 0.0f;
                    s_demo_seg = (s_demo_seg + 1) % n;
                } else {
                    float f = s_demo_seg_dist / len;
                    st->map_x_m = (int16_t)(x0 + dx * f);
                    st->map_y_m = (int16_t)(y0 + dy * f);

                    // Target heading in deg*10 (0=North/+Y, 900=East/+X)
                    float deg = atan2f(dx, dy) * (180.0f / (float)M_PI);
                    if (deg < 0.0f) deg += 360.0f;
                    int target_h = (int)(deg * 10.0f);
                    int diff = target_h - (int)st->map_heading_deg10;
                    if (diff > 1800) diff -= 3600;
                    if (diff < -1800) diff += 3600;
                    int nh = (int)st->map_heading_deg10 + diff / 8;
                    if (nh < 0) nh += 3600;
                    if (nh >= 3600) nh -= 3600;
                    st->map_heading_deg10 = (uint16_t)nh;
                    break;
                }
            }
        }
    } else if (st->pkt.flags & YF_GPS_FIX) {
        // Convert live GPS (lat/lon * 1e6) to local Valencia meters
        int64_t dlon = (int64_t)st->pkt.gps_lon_e6 - VMAP_ORIGIN_LON_E6;
        int64_t dlat = (int64_t)st->pkt.gps_lat_e6 - VMAP_ORIGIN_LAT_E6;
        int32_t xm = (int32_t)((dlon * VMAP_M_PER_DEG_LON) / 1000000LL);
        int32_t ym = (int32_t)((dlat * VMAP_M_PER_DEG_LAT) / 1000000LL);
        if (xm < -32000) xm = -32000;
        if (xm >  32000) xm =  32000;
        if (ym < -32000) ym = -32000;
        if (ym >  32000) ym =  32000;

        // Smooth 60 FPS interpolation between 1-4 Hz GPS packets (snap if >250m jump)
        float tx = (float)xm;
        float ty = (float)ym;
        if (!s_live_init || fabsf(tx - s_live_x) > 250.0f || fabsf(ty - s_live_y) > 250.0f) {
            s_live_x = tx;
            s_live_y = ty;
            s_live_init = true;
        } else {
            s_live_x += (tx - s_live_x) * 0.14f;
            s_live_y += (ty - s_live_y) * 0.14f;
        }
        st->map_x_m = (int16_t)lroundf(s_live_x);
        st->map_y_m = (int16_t)lroundf(s_live_y);

        int target_h = st->pkt.gps_heading_x10 % 3600;
        int diff = target_h - (int)st->map_heading_deg10;
        if (diff > 1800) diff -= 3600;
        if (diff < -1800) diff += 3600;
        int nh = (int)st->map_heading_deg10 + diff / 8;
        if (nh < 0) nh += 3600;
        if (nh >= 3600) nh -= 3600;
        st->map_heading_deg10 = (uint16_t)nh;
    } else {
        s_live_init = false;
    }

    // Dynamic NFS Most Wanted speed zoom (Q12 px/m)
    int32_t target_zoom;
    if (st->map_auto_zoom) {
        int spd = st->pkt.speed_kmh;
        if (spd > 150) spd = 150;
        target_zoom = 900 - (spd * 500) / 150; // 900 (~0.22) slow -> 400 (~0.10) fast
    } else {
        target_zoom = st->map_manual_zoom_q12;
    }
    st->map_zoom_q12 = (int16_t)(st->map_zoom_q12 + (target_zoom - st->map_zoom_q12) / 8);
}

// ── Fast Integer Cohen-Sutherland Clipping to Map Viewport ──────────────────

enum {
    CLIP_LEFT   = 1,
    CLIP_RIGHT  = 2,
    CLIP_TOP    = 4,
    CLIP_BOTTOM = 8
};

static int outcode(int x, int y) {
    int c = 0;
    if (x < MAP_X0 + 1)      c |= CLIP_LEFT;
    else if (x > MAP_X1 - 2) c |= CLIP_RIGHT;
    if (y < MAP_Y0 + 1)      c |= CLIP_TOP;
    else if (y > MAP_Y1 - 2) c |= CLIP_BOTTOM;
    return c;
}

static bool clip_segment(int *x0, int *y0, int *x1, int *y1) {
    int c0 = outcode(*x0, *y0);
    int c1 = outcode(*x1, *y1);

    for (int iter = 0; iter < 8; iter++) {
        if ((c0 | c1) == 0) return true;
        if (c0 & c1) return false;

        int co = c0 ? c0 : c1;
        int x = 0, y = 0;
        int dx = *x1 - *x0;
        int dy = *y1 - *y0;

        if (co & CLIP_TOP) {
            y = MAP_Y0 + 1;
            x = dy ? (*x0 + (dx * (y - *y0)) / dy) : *x0;
        } else if (co & CLIP_BOTTOM) {
            y = MAP_Y1 - 2;
            x = dy ? (*x0 + (dx * (y - *y0)) / dy) : *x0;
        } else if (co & CLIP_RIGHT) {
            x = MAP_X1 - 2;
            y = dx ? (*y0 + (dy * (x - *x0)) / dx) : *y0;
        } else {
            x = MAP_X0 + 1;
            y = dx ? (*y0 + (dy * (x - *x0)) / dx) : *y0;
        }

        if (co == c0) {
            *x0 = x; *y0 = y; c0 = outcode(x, y);
        } else {
            *x1 = x; *y1 = y; c1 = outcode(x, y);
        }
    }
    return false;
}

static inline void fast_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t col, bool thick) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    if (thick) {
        for (;;) {
            uint16_t *p = fb + (y0 << 8) + x0;
            p[0] = col;
            p[1] = col;
            p[256] = col;
            if (x0 == x1 && y0 == y1) break;
            int e2 = err << 1;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    } else {
        for (;;) {
            fb[(y0 << 8) + x0] = col;
            if (x0 == x1 && y0 == y1) break;
            int e2 = err << 1;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

static void draw_clipped_road_seg(uint16_t *fb, int x0, int y0, int x1, int y1,
                                  uint16_t col, bool thick) {
    if (!clip_segment(&x0, &y0, &x1, &y1)) return;
    fast_line(fb, x0, y0, x1, y1, col, thick);
}

static void draw_circle_outline_clipped(uint16_t *fb, int cx, int cy, int r, uint16_t col) {
    int x = r, y = 0, err = 1 - x;
    while (x >= y) {
        int pts[8][2] = {
            { cx + x, cy + y }, { cx + y, cy + x },
            { cx - y, cy + x }, { cx - x, cy + y },
            { cx - x, cy - y }, { cx - y, cy - x },
            { cx + y, cy - x }, { cx + x, cy - y },
        };
        for (int i = 0; i < 8; i++) {
            int px = pts[i][0], py = pts[i][1];
            if (px >= MAP_X0 && px <= MAP_X1 && py >= MAP_Y0 && py <= MAP_Y1) {
                fb[py * SCREEN_W + px] = col;
            }
        }
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

static void draw_player_chevron(uint16_t *fb, int cx, int cy) {
    // Sharp NFS Most Wanted triangular chevron pointing UP
    for (int dy = -7; dy <= 5; dy++) {
        int half_w = (dy + 7) / 2;
        int inner_cut = (dy > 2) ? (dy - 2) * 2 : -1;
        for (int dx = -half_w - 1; dx <= half_w + 1; dx++) {
            if (inner_cut >= 0 && abs(dx) < inner_cut) continue;
            bool is_edge = (abs(dx) == half_w + 1) || (dy == -7) || (dy == 5) ||
                           (inner_cut >= 0 && abs(dx) == inner_cut);
            gfx_pixel(fb, cx + dx, cy + dy, is_edge ? COL_MAP_CASING : COL_WHITE);
        }
    }
}

void minimap_render(const AppState *st, uint16_t *fb) {
    // 1. Dark Most Wanted radar background
    gfx_fill_rect(fb, MAP_X0, MAP_Y0, MAP_W, MAP_H, COL_MAP_BG);

    // Subtle concentric radar rings
    draw_circle_outline_clipped(fb, MAP_CX, MAP_CY, 30, COL_MAP_RING);
    draw_circle_outline_clipped(fb, MAP_CX, MAP_CY, 62, COL_MAP_RING);
    draw_circle_outline_clipped(fb, MAP_CX, MAP_CY, 96, COL_MAP_RING);

    // 2. Integer fixed-point world-to-screen transform
    int ang_idx = st->map_heading_up ? (((int)st->map_heading_deg10 * 256) / 3600) & 255 : 0;
    int32_t cosA = s_cos_q12[ang_idx];
    int32_t sinA = s_sin_q12[ang_idx];
    int32_t scale = st->map_zoom_q12; // Q12 pixels per meter

    // View radius in meters for fast spatial grid + AABB culling
    int32_t view_r = (165 * 4096) / (scale > 100 ? scale : 100) + 80;
    int32_t min_vx = (int32_t)st->map_x_m - view_r;
    int32_t max_vx = (int32_t)st->map_x_m + view_r;
    int32_t min_vy = (int32_t)st->map_y_m - view_r;
    int32_t max_vy = (int32_t)st->map_y_m + view_r;
    bool show_res = (scale >= 580);

    // Clamp grid cell range (typically only 1x1 to 2x2 cells = ~200-500 roads instead of 13,423!)
    int gx0 = (min_vx - VMAP_GRID_MIN) / VMAP_GRID_CELL;
    int gx1 = (max_vx - VMAP_GRID_MIN) / VMAP_GRID_CELL;
    int gy0 = (min_vy - VMAP_GRID_MIN) / VMAP_GRID_CELL;
    int gy1 = (max_vy - VMAP_GRID_MIN) / VMAP_GRID_CELL;
    if (gx0 < 0) gx0 = 0;
    if (gx1 >= VMAP_GRID_N) gx1 = VMAP_GRID_N - 1;
    if (gy0 < 0) gy0 = 0;
    if (gy1 >= VMAP_GRID_N) gy1 = VMAP_GRID_N - 1;

    uint16_t stamp = ++s_cur_stamp;
    if (stamp == 0) {
        for (int k = 0; k < VMAP_ROAD_COUNT; k++) s_road_stamp[k] = 0;
        stamp = s_cur_stamp = 1;
    }

    // Two-pass over visible cells: pass 0 = minor roads (cls 2..3), pass 1 = major roads on top (cls 0..1)
    for (int pass = 0; pass < 2; pass++) {
        uint16_t pstamp = (uint16_t)(stamp + pass);
        if (pass == 1) s_cur_stamp++;
        for (int gy = gy0; gy <= gy1; gy++) {
            for (int gx = gx0; gx <= gx1; gx++) {
                int cell = gy * VMAP_GRID_N + gx;
                uint32_t off0 = VMAP_GRID_OFF[cell];
                uint32_t off1 = VMAP_GRID_OFF[cell + 1];
                for (uint32_t k = off0; k < off1; k++) {
                    uint16_t rid = VMAP_GRID_IDS[k];
                    if (s_road_stamp[rid] == pstamp) continue;
                    s_road_stamp[rid] = pstamp;

                    const VMapRoad *r = &VMAP_ROADS[rid];
                    if (pass == 0) {
                        if (r->cls < 2) continue;
                        if (r->cls == 3 && !show_res) continue;
                    } else {
                        if (r->cls >= 2) continue;
                    }

                    if (r->maxx < min_vx || r->minx > max_vx ||
                        r->maxy < min_vy || r->miny > max_vy) {
                        continue;
                    }

                    uint16_t col;
                    bool thick = false;
                    switch (r->cls) {
                        case 0:  col = COL_MAP_GOLD;    thick = true;  break;
                        case 1:  col = COL_MAP_PRIMARY; thick = true;  break;
                        case 2:  col = COL_MAP_SEC;     thick = false; break;
                        default: col = COL_MAP_RES;     thick = false; break;
                    }

                    const int16_t *pts = &VMAP_PTS[r->start * 2];
                    int cnt = r->count;

                    int32_t dx0 = (int32_t)pts[0] - st->map_x_m;
                    int32_t dy0 = (int32_t)pts[1] - st->map_y_m;
                    int32_t rx0 = (dx0 * cosA - dy0 * sinA) >> 12;
                    int32_t ry0 = (dx0 * sinA + dy0 * cosA) >> 12;
                    int sx0 = MAP_CX + (int)((rx0 * scale) >> 12);
                    int sy0 = MAP_CY - (int)((ry0 * scale) >> 12);

                    for (int j = 1; j < cnt; j++) {
                        int32_t dx1 = (int32_t)pts[j * 2] - st->map_x_m;
                        int32_t dy1 = (int32_t)pts[j * 2 + 1] - st->map_y_m;
                        int32_t rx1 = (dx1 * cosA - dy1 * sinA) >> 12;
                        int32_t ry1 = (dx1 * sinA + dy1 * cosA) >> 12;
                        int sx1 = MAP_CX + (int)((rx1 * scale) >> 12);
                        int sy1 = MAP_CY - (int)((ry1 * scale) >> 12);

                        draw_clipped_road_seg(fb, sx0, sy0, sx1, sy1, col, thick);
                        sx0 = sx1;
                        sy0 = sy1;
                    }
                }
            }
        }
    }

    // 3. Pulsing radar ring + player chevron
    int pulse_r = 7 + (int)((st->frame / 3) % 12);
    draw_circle_outline_clipped(fb, MAP_CX, MAP_CY, pulse_r, COL_AMBER_DIM);
    draw_player_chevron(fb, MAP_CX, MAP_CY);

    // 4. Top-left North compass badge
    int nx = MAP_X0 + 16, ny = MAP_Y0 + 16;
    gfx_fill_circle(fb, nx, ny, 9, COL_MAP_HUD_BG);
    draw_circle_outline_clipped(fb, nx, ny, 9, COL_MAP_GOLD);
    int n_idx = (256 - ang_idx) & 255;
    int px = nx + ((s_sin_q12[n_idx] * 7) >> 12);
    int py = ny - ((s_cos_q12[n_idx] * 7) >> 12);
    gfx_fill_circle(fb, px, py, 2, COL_RED);
    gfx_text_center(fb, nx, ny - 3, "N", COL_WHITE, 1);

    // 5. Top-right GPS status pill
    const char *gps_txt = "SIN GPS";
    uint16_t gps_col = COL_AMBER;
    if (st->demo_mode) {
        gps_txt = "GPS DEMO";
        gps_col = COL_MAP_GOLD_HI;
    } else if (st->pkt.flags & YF_GPS_FIX) {
        gps_txt = "GPS FIX";
        gps_col = COL_GREEN;
    }
    gfx_fill_rect(fb, MAP_X1 - 54, MAP_Y0 + 4, 51, 13, COL_MAP_HUD_BG);
    gfx_rect(fb, MAP_X1 - 54, MAP_Y0 + 4, 51, 13, gps_col);
    gfx_text_center(fb, MAP_X1 - 28, MAP_Y0 + 7, gps_txt, gps_col, 1);

    // 6. Bottom-right Zoom +/- touch buttons
    gfx_fill_rect(fb, MAP_X1 - 21, MAP_Y1 - 44, 18, 18, COL_CARD);
    gfx_rect(fb, MAP_X1 - 21, MAP_Y1 - 44, 18, 18, COL_BORDER);
    gfx_text_center(fb, MAP_X1 - 12, MAP_Y1 - 38, "+", COL_WHITE, 1);

    gfx_fill_rect(fb, MAP_X1 - 21, MAP_Y1 - 22, 18, 18, COL_CARD);
    gfx_rect(fb, MAP_X1 - 21, MAP_Y1 - 22, 18, 18, COL_BORDER);
    gfx_text_center(fb, MAP_X1 - 12, MAP_Y1 - 16, "-", COL_WHITE, 1);

    // 7. Bottom-left Valencia zone banner
    char zbuf[28];
    snprintf(zbuf, sizeof(zbuf), "VAL: %s", nearest_zone(st->map_x_m, st->map_y_m));
    gfx_fill_rect(fb, MAP_X0 + 4, MAP_Y1 - 17, 152, 14, COL_MAP_HUD_BG);
    gfx_fill_rect(fb, MAP_X0 + 4, MAP_Y1 - 17, 3, 14, COL_MAP_GOLD);
    gfx_text(fb, MAP_X0 + 10, MAP_Y1 - 13, zbuf, COL_WHITE, 1);

    // 8. Outer Most Wanted metallic frame + gold corner brackets
    gfx_rect(fb, MAP_X0, MAP_Y0, MAP_W, MAP_H, COL_BORDER);
    gfx_fill_rect(fb, MAP_X0, MAP_Y0, 18, 2, COL_MAP_GOLD);
    gfx_fill_rect(fb, MAP_X0, MAP_Y0, 2, 14, COL_MAP_GOLD);
    gfx_fill_rect(fb, MAP_X1 - 17, MAP_Y1 - 1, 18, 2, COL_MAP_GOLD);
    gfx_fill_rect(fb, MAP_X1 - 1, MAP_Y1 - 13, 2, 14, COL_MAP_GOLD);
}
