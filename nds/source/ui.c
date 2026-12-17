#include "ui.h"
#include "gfx.h"
#include "minimap.h"
#include "yaris_sprite.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint16_t temp_color(int16_t c) {
    if (c >= 100) return COL_RED;
    if (c >= 95)  return COL_AMBER;
    if (c >= 70)  return COL_GREEN;
    return COL_CYAN;
}

static uint16_t cyl_color(uint8_t s) {
    switch (s) {
        case CYL_OK:    return COL_GREEN;
        case CYL_WARN:  return COL_AMBER;
        case CYL_FAULT: return COL_RED;
        default:        return COL_MUTED;
    }
}

static const char *cyl_label(uint8_t s) {
    switch (s) {
        case CYL_OK:    return "OK";
        case CYL_WARN:  return "WARN";
        case CYL_FAULT: return "FALLA";
        default:        return "--";
    }
}

void ui_init(AppState *st) {
    memset(st, 0, sizeof(*st));
    st->tab = TAB_MAPA;
    st->conn = CONN_DEMO;
    st->demo_mode = true;
    st->shift_rpm = 5800;
    st->max_coolant = -40;
    minimap_init(st);
}

void ui_update_peaks(AppState *st) {
    if (st->pkt.rpm > st->max_rpm) st->max_rpm = st->pkt.rpm;
    if (st->pkt.speed_kmh > st->max_speed) st->max_speed = st->pkt.speed_kmh;
    if (st->pkt.coolant_c > st->max_coolant) st->max_coolant = st->pkt.coolant_c;
}

// ── Top Screen Mode 1 (TACO / SETUP): Circular JDM Tachometer ───────────────

static void render_top_dash(const AppState *st, uint16_t *fb) {
    const YarisPacket *p = &st->pkt;
    char buf[32];

    gfx_clear(fb, COL_BG);

    bool shift_flash = (p->rpm >= st->shift_rpm) && ((st->frame / 6) & 1);
    if (shift_flash) {
        gfx_rect(fb, 0, 0, SCREEN_W, SCREEN_H, COL_RED);
        gfx_rect(fb, 1, 1, SCREEN_W - 2, SCREEN_H - 2, COL_RED);
    }

    gfx_text(fb, 6, 5, "YARIS 2NZ-FE", COL_MUTED, 1);
    if (shift_flash) {
        gfx_text_center(fb, 128, 5, "SHIFT!", COL_RED, 1);
    }
    const char *st_txt = "SIN WIFI";
    uint16_t st_col = COL_RED;
    if (st->conn == CONN_OK)            { st_txt = "OBD OK";   st_col = COL_GREEN; }
    else if (st->conn == CONN_DEMO)     { st_txt = "DEMO";     st_col = COL_CYAN;  }
    else if (st->conn == CONN_WIFI_ONLY){ st_txt = "ESP32 OK"; st_col = COL_AMBER; }
    else if (st->conn == CONN_CONNECTING){ st_txt = "WIFI..."; st_col = COL_AMBER; }
    gfx_text_right(fb, 250, 5, st_txt, st_col, 1);
    gfx_hline(fb, 6, 16, 244, COL_DIM);

    const int cx = 128, cy = 108;
    const int r_in = 46, r_out = 56;
    gfx_arc_ring(fb, cx, cy, r_in, r_out, 135.0f, 405.0f, COL_DIM);

    float rpm_clamped = (float)(p->rpm > 8000 ? 8000 : p->rpm);
    float end_deg = 135.0f + (rpm_clamped / 8000.0f) * 270.0f;

    if (end_deg > 135.0f) {
        float d1 = end_deg < 303.75f ? end_deg : 303.75f;
        gfx_arc_ring(fb, cx, cy, r_in, r_out, 135.0f, d1, COL_CYAN);
    }
    if (end_deg > 303.75f) {
        float d2 = end_deg < 344.25f ? end_deg : 344.25f;
        gfx_arc_ring(fb, cx, cy, r_in, r_out, 303.75f, d2, COL_AMBER);
    }
    gfx_arc_ring(fb, cx, cy, r_out - 2, r_out, 344.25f, 405.0f, COL_RED);
    if (end_deg > 344.25f) {
        gfx_arc_ring(fb, cx, cy, r_in, r_out, 344.25f, end_deg, COL_RED);
    }

    for (int k = 0; k <= 8; k++) {
        float deg = 135.0f + (k / 8.0f) * 270.0f;
        float rad = deg * ((float)M_PI / 180.0f);
        float c = cosf(rad), s = sinf(rad);
        gfx_line(fb, cx + (int)(c * (r_in - 1)), cy + (int)(s * (r_in - 1)),
                     cx + (int)(c * (r_out + 1)), cy + (int)(s * (r_out + 1)), COL_BG);
        buf[0] = (char)('0' + k);
        buf[1] = '\0';
        uint16_t nc = (k >= 7) ? COL_RED : (k >= 5 ? COL_AMBER : COL_CYAN);
        gfx_text(fb, cx + (int)(c * 37.0f) - 2, cy + (int)(s * 37.0f) - 3, buf, nc, 1);
    }

    {
        float rad = end_deg * ((float)M_PI / 180.0f);
        float c = cosf(rad), s = sinf(rad);
        gfx_thick_line(fb, cx + (int)(c * 24.0f), cy + (int)(s * 24.0f),
                           cx + (int)(c * 48.0f), cy + (int)(s * 48.0f), COL_ORANGE);
    }

    snprintf(buf, sizeof(buf), "%u", (unsigned)p->rpm);
    gfx_text_center(fb, cx, cy - 8, buf, COL_WHITE, 2);
    gfx_text_center(fb, cx, cy + 10, "RPM", COL_MUTED, 1);

    uint16_t tc = temp_color(p->coolant_c);
    gfx_text(fb, 6, 26, "COOLANT", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%d~C", (int)p->coolant_c);
    gfx_text(fb, 6, 37, buf, tc, 2);
    gfx_hbar(fb, 6, 55, 50, 4, (p->coolant_c - 40.0f) / 80.0f, tc, COL_DIM);

    gfx_text(fb, 6, 76, "IAT", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%d~C", (int)p->iat_c);
    gfx_text(fb, 6, 87, buf, COL_WHITE, 2);

    gfx_text(fb, 6, 126, "MAF", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%u.%u", (unsigned)(p->maf_x10 / 10), (unsigned)(p->maf_x10 % 10));
    gfx_text(fb, 6, 137, buf, COL_WHITE, 2);
    gfx_text(fb, 6, 155, "g/s", COL_MUTED, 1);

    gfx_text_right(fb, 250, 26, "KM/H", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%u", (unsigned)p->speed_kmh);
    gfx_text_right(fb, 250, 37, buf, COL_WHITE, 2);

    gfx_text_right(fb, 250, 76, "TPS", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)p->throttle_pct);
    gfx_text_right(fb, 250, 87, buf, COL_WHITE, 2);
    gfx_hbar(fb, 200, 105, 50, 4, p->throttle_pct / 100.0f, COL_CYAN, COL_DIM);

    gfx_text_right(fb, 250, 126, "BATT", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%u.%uV", (unsigned)(p->batt_mv / 1000), (unsigned)((p->batt_mv % 1000) / 100));
    uint16_t bc = (p->batt_mv < 12000) ? COL_RED : (p->batt_mv < 13000 ? COL_AMBER : COL_GREEN);
    gfx_text_right(fb, 250, 137, buf, bc, 1);
    gfx_hbar(fb, 200, 149, 50, 4, (p->batt_mv - 11000.0f) / 3800.0f, bc, COL_DIM);

    if (p->coolant_c >= 100) {
        gfx_fill_rect(fb, 60, 174, 136, 14, COL_RED);
        gfx_text_center(fb, 128, 178, "ALERTA TEMPERATURA!", COL_WHITE, 1);
    }
}

// ── Top Screen Mode 2 (CIL / DTC): Blue Yaris + Speed Panel + TEMP Bar ──────

static void render_top_yaris(const AppState *st, uint16_t *fb) {
    const YarisPacket *p = &st->pkt;
    char buf[32];

    gfx_clear(fb, COL_BG);

    gfx_rect(fb, 6, 5, 244, 16, COL_BORDER);
    int lit = (int)((p->rpm * 24u) / 8000u);
    if (lit > 24) lit = 24;
    gfx_seg_bar(fb, 9, 8, 238, 10, 24, lit, COL_GREEN, COL_YELLOW, COL_RED);

    // RPM readout + live connection status badge (always visible!)
    snprintf(buf, sizeof(buf), "%u RPM", (unsigned)p->rpm);
    gfx_text_center(fb, 110, 26, buf, (p->rpm >= st->shift_rpm) ? COL_RED : COL_GREEN, 1);

    const char *st_txt = "SIN WIFI";
    uint16_t st_col = COL_RED;
    if (st->conn == CONN_OK)             { st_txt = "OBD OK";   st_col = COL_GREEN; }
    else if (st->conn == CONN_DEMO)      { st_txt = "DEMO";     st_col = COL_CYAN;  }
    else if (st->conn == CONN_WIFI_ONLY) { st_txt = "ESP32 OK"; st_col = COL_AMBER; }
    else if (st->conn == CONN_CONNECTING){ st_txt = "WIFI...";  st_col = COL_AMBER; }

    gfx_fill_rect(fb, 190, 24, 60, 11, COL_CARD);
    gfx_rect(fb, 190, 24, 60, 11, st_col);
    gfx_text_center(fb, 220, 26, st_txt, st_col, 1);

    // VELOCIDAD panel
    gfx_fill_rect(fb, 8, 40, 116, 98, COL_CARD);
    gfx_rect(fb, 8, 40, 116, 98, COL_BORDER);
    gfx_fill_rect(fb, 9, 41, 114, 15, COL_CARD_DARK);
    gfx_hline(fb, 9, 56, 114, COL_DIM);
    gfx_text_center(fb, 66, 45, "VELOCIDAD", COL_MUTED, 1);

    snprintf(buf, sizeof(buf), "%u", (unsigned)p->speed_kmh);
    gfx_text_right(fb, 84, 65, buf, COL_WHITE, 3);
    gfx_text(fb, 88, 79, "KM/H", COL_MUTED, 1);

    gfx_rect(fb, 16, 96, 100, 9, COL_DIM);
    gfx_hbar(fb, 18, 98, 96, 5, p->speed_kmh / 180.0f, COL_CYAN, COL_CARD_DARK);

    snprintf(buf, sizeof(buf), "MAX %u KM/H", (unsigned)st->max_speed);
    gfx_text_center(fb, 66, 117, buf, COL_MUTED, 1);

    // Blue Yaris sprite + TEMP bar
    int sx = 132 + (116 - YARIS_SPRITE_W) / 2;
    gfx_sprite(fb, sx, 44, YARIS_SPRITE, YARIS_SPRITE_W, YARIS_SPRITE_H);

    uint16_t tc = temp_color(p->coolant_c);
    int temp_segs = 12;
    int temp_lit = (int)(((p->coolant_c - 40) * temp_segs) / 70);
    if (temp_lit < 1 && p->coolant_c > 0) temp_lit = 1;
    if (temp_lit > temp_segs) temp_lit = temp_segs;
    gfx_rect(fb, 134, 108, 112, 11, COL_BORDER);
    gfx_seg_bar(fb, 136, 110, 108, 7, temp_segs, temp_lit, COL_CYAN, COL_GREEN, COL_RED);

    snprintf(buf, sizeof(buf), "TEMP %d~C", (int)p->coolant_c);
    gfx_text_center(fb, 190, 124, buf, tc, 1);

    // Bottom Telemetry Strip
    gfx_fill_rect(fb, 8, 148, 240, 36, COL_CARD_DARK);
    gfx_rect(fb, 8, 148, 240, 36, COL_DIM);

    gfx_text_center(fb, 48, 154, "LOAD", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)p->engine_load);
    gfx_text_center(fb, 48, 167, buf, COL_WHITE, 1);

    gfx_vline(fb, 88, 153, 26, COL_DIM);
    gfx_text_center(fb, 128, 154, "STFT", COL_MUTED, 1);
    int stft_abs = p->stft_x10 < 0 ? -p->stft_x10 : p->stft_x10;
    snprintf(buf, sizeof(buf), "%c%d.%d%%", p->stft_x10 < 0 ? '-' : '+', stft_abs / 10, stft_abs % 10);
    gfx_text_center(fb, 128, 167, buf, (stft_abs > 100) ? COL_AMBER : COL_WHITE, 1);

    gfx_vline(fb, 168, 153, 26, COL_DIM);
    gfx_text_center(fb, 208, 154, "BATT", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "%u.%uV", (unsigned)(p->batt_mv / 1000), (unsigned)((p->batt_mv % 1000) / 100));
    gfx_text_center(fb, 208, 167, buf, (p->batt_mv < 12000) ? COL_RED : COL_GREEN, 1);
}

// ── Bottom Touchscreen: 5-Tab Bar + Views ───────────────────────────────────

static void render_tabs(const AppState *st, uint16_t *fb) {
    static const char *NAMES[TAB_COUNT] = { "MAPA", "GRAL", "TACO", "CIL", "DTC", "SET" };
    for (int i = 0; i < TAB_COUNT; i++) {
        int x = 4 + i * 42;
        bool active = (st->tab == (UiTab)i);
        uint16_t accent = (i == TAB_MAPA) ? RGB555(232, 168, 40) : COL_CYAN;
        gfx_fill_rect(fb, x, 6, 40, 20, active ? COL_CARD : COL_CARD_DARK);
        gfx_rect(fb, x, 6, 40, 20, active ? accent : COL_BORDER);
        if (active) {
            gfx_hline(fb, x + 1, 7, 38, accent);
        }
        gfx_text_center(fb, x + 20, 13, NAMES[i], active ? COL_WHITE : COL_MUTED, 1);
    }
    gfx_hline(fb, 4, 29, 248, COL_DIM);
}

static void draw_mini_stat(uint16_t *fb, int x, int y, const char *lbl, const char *val, uint16_t vcol) {
    gfx_fill_rect(fb, x, y, 118, 26, COL_CARD);
    gfx_rect(fb, x, y, 118, 26, COL_DIM);
    gfx_text(fb, x + 6, y + 9, lbl, COL_MUTED, 1);
    gfx_text_right(fb, x + 112, y + 9, val, vcol, 1);
}

static void render_bot_general(const AppState *st, uint16_t *fb) {
    const YarisPacket *p = &st->pkt;
    char buf[32];

    // 2x4 grid of ALL live car stats
    snprintf(buf, sizeof(buf), "%u", (unsigned)p->rpm);
    draw_mini_stat(fb, 6, 34, "RPM", buf, COL_WHITE);

    snprintf(buf, sizeof(buf), "%d~C", (int)p->coolant_c);
    draw_mini_stat(fb, 132, 34, "COOLANT", buf, temp_color(p->coolant_c));

    snprintf(buf, sizeof(buf), "%d~C", (int)p->iat_c);
    draw_mini_stat(fb, 6, 65, "IAT", buf, COL_WHITE);

    snprintf(buf, sizeof(buf), "%u.%ug/s", (unsigned)(p->maf_x10 / 10), (unsigned)(p->maf_x10 % 10));
    draw_mini_stat(fb, 132, 65, "MAF", buf, COL_WHITE);

    snprintf(buf, sizeof(buf), "%u%%", (unsigned)p->throttle_pct);
    draw_mini_stat(fb, 6, 96, "TPS", buf, COL_CYAN);

    snprintf(buf, sizeof(buf), "%u%%", (unsigned)p->engine_load);
    draw_mini_stat(fb, 132, 96, "CARGA", buf, COL_WHITE);

    int sa = p->stft_x10 < 0 ? -p->stft_x10 : p->stft_x10;
    snprintf(buf, sizeof(buf), "%c%d.%d%%", p->stft_x10 < 0 ? '-' : '+', sa / 10, sa % 10);
    draw_mini_stat(fb, 6, 127, "STFT", buf, sa > 100 ? COL_AMBER : COL_WHITE);

    int la = p->ltft_x10 < 0 ? -p->ltft_x10 : p->ltft_x10;
    snprintf(buf, sizeof(buf), "%c%d.%d%%", p->ltft_x10 < 0 ? '-' : '+', la / 10, la % 10);
    draw_mini_stat(fb, 132, 127, "LTFT", buf, la > 150 ? COL_AMBER : COL_WHITE);

    // Compact session summary footer
    gfx_fill_rect(fb, 6, 160, 244, 24, COL_CARD_DARK);
    gfx_rect(fb, 6, 160, 244, 24, COL_DIM);
    snprintf(buf, sizeof(buf), "MAX:%uKMH %uRPM %d~C",
             (unsigned)st->max_speed, (unsigned)st->max_rpm, (int)st->max_coolant);
    gfx_text_center(fb, 128, 169, buf, COL_MUTED, 1);
}

static void draw_stat_row(uint16_t *fb, int y, const char *label, const char *val, uint16_t val_col) {
    gfx_fill_rect(fb, 8, y, 240, 23, COL_CARD);
    gfx_rect(fb, 8, y, 240, 23, COL_DIM);
    gfx_text(fb, 15, y + 8, label, COL_MUTED, 1);
    gfx_text_right(fb, 241, y + 8, val, val_col, 1);
}

static void render_bot_dash(const AppState *st, uint16_t *fb) {
    const YarisPacket *p = &st->pkt;
    char buf[32];

    snprintf(buf, sizeof(buf), "%u RPM", (unsigned)st->shift_rpm);
    draw_stat_row(fb, 35, "SHIFT LIGHT", buf, COL_AMBER);

    snprintf(buf, sizeof(buf), "%u RPM", (unsigned)st->max_rpm);
    draw_stat_row(fb, 63, "MAX RPM", buf, COL_WHITE);

    snprintf(buf, sizeof(buf), "%d~C", (int)st->max_coolant);
    draw_stat_row(fb, 91, "MAX TEMP", buf, temp_color(st->max_coolant));

    snprintf(buf, sizeof(buf), "%u.%u L/100", (unsigned)(p->l100_x10 / 10), (unsigned)(p->l100_x10 % 10));
    draw_stat_row(fb, 119, "CONSUMO", buf, COL_CYAN);

    const char *pill = "SIN CONEXION";
    uint16_t pcol = COL_RED;
    if (st->conn == CONN_OK)            { pill = "ESP32 CONECTADO";  pcol = COL_GREEN; }
    else if (st->conn == CONN_DEMO)     { pill = "MODO DEMO ACTIVO"; pcol = COL_CYAN;  }
    else if (st->conn == CONN_WIFI_ONLY){ pill = "ESPERANDO ELM327"; pcol = COL_AMBER; }
    else if (st->conn == CONN_CONNECTING){ pill = "CONECTANDO WIFI"; pcol = COL_AMBER; }

    gfx_fill_rect(fb, 8, 154, 142, 26, COL_CARD_DARK);
    gfx_rect(fb, 8, 154, 142, 26, pcol);
    gfx_text_center(fb, 79, 164, pill, pcol, 1);

    gfx_fill_rect(fb, 158, 154, 90, 26, COL_CARD);
    gfx_rect(fb, 158, 154, 90, 26, COL_BORDER);
    gfx_text_center(fb, 203, 164, "RECONECTAR", COL_WHITE, 1);
}

static void render_bot_cyl(const AppState *st, uint16_t *fb) {
    const YarisPacket *p = &st->pkt;
    char buf[32];

    for (int i = 0; i < 4; i++) {
        int col_i = i % 2;
        int row_i = i / 2;
        int x = 8 + col_i * 124;
        int y = 36 + row_i * 58;
        uint8_t cs = p->cyl_status[i];
        uint16_t cc = cyl_color(cs);
        uint16_t border = (cs == CYL_FAULT) ? COL_RED : (cs == CYL_WARN ? COL_AMBER : COL_BORDER);
        uint16_t bg = (cs == CYL_FAULT) ? COL_RED_DIM : (cs == CYL_WARN ? COL_AMBER_DIM : COL_CARD);

        gfx_fill_rect(fb, x, y, 116, 52, bg);
        gfx_rect(fb, x, y, 116, 52, border);

        snprintf(buf, sizeof(buf), "CIL %d", i + 1);
        gfx_text(fb, x + 8, y + 9, buf, COL_WHITE, 2);

        gfx_fill_rect(fb, x + 76, y + 8, 34, 15, COL_CARD_DARK);
        gfx_rect(fb, x + 76, y + 8, 34, 15, cc);
        gfx_text_center(fb, x + 93, y + 12, cyl_label(cs), cc, 1);

        snprintf(buf, sizeof(buf), "MISF: %u", (unsigned)p->misfire[i]);
        gfx_text(fb, x + 8, y + 34, buf, COL_MUTED, 1);
    }

    gfx_fill_rect(fb, 8, 156, 240, 26, COL_CARD_DARK);
    gfx_rect(fb, 8, 156, 240, 26, COL_DIM);
    gfx_text(fb, 16, 166, "SOLO LECTURA", COL_MUTED, 1);
    snprintf(buf, sizeof(buf), "DTC: %u CODIGOS", (unsigned)p->dtc_count);
    gfx_text_right(fb, 240, 166, buf, p->dtc_count > 0 ? COL_RED : COL_GREEN, 1);
}

static void render_bot_dtc(const AppState *st, uint16_t *fb) {
    const YarisPacket *p = &st->pkt;
    char buf[40];

    if (p->dtc_count == 0) {
        gfx_fill_rect(fb, 12, 56, 232, 76, COL_CARD);
        gfx_rect(fb, 12, 56, 232, 76, COL_GREEN);
        gfx_text_center(fb, 128, 78, "SIN CODIGOS DE FALLA", COL_GREEN, 1);
        gfx_text_center(fb, 128, 98, "MOTOR 2NZ-FE OK", COL_MUTED, 1);
        return;
    }

    int count = p->dtc_count > YARIS_MAX_DTCS ? YARIS_MAX_DTCS : p->dtc_count;
    for (int i = 0; i < count; i++) {
        int y = 36 + i * 24;
        bool pend = (p->dtc_pending & (1u << i)) != 0;
        uint16_t c = pend ? COL_AMBER : COL_RED;
        gfx_fill_rect(fb, 8, y, 240, 20, COL_CARD);
        gfx_rect(fb, 8, y, 240, 20, c);
        snprintf(buf, sizeof(buf), "%s", p->dtcs[i]);
        gfx_text(fb, 16, y + 6, buf, COL_WHITE, 1);
        gfx_text_right(fb, 240, y + 6, pend ? "PENDIENTE" : "ACTIVO", c, 1);
    }
}

static void render_bot_setup(const AppState *st, uint16_t *fb) {
    char buf[32];

    gfx_fill_rect(fb, 8, 38, 240, 28, COL_CARD);
    gfx_rect(fb, 8, 38, 240, 28, COL_DIM);
    gfx_text(fb, 16, 48, "MODO DEMO", COL_WHITE, 1);
    gfx_fill_rect(fb, 178, 43, 62, 18, st->demo_mode ? COL_CYAN : COL_CARD_DARK);
    gfx_rect(fb, 178, 43, 62, 18, st->demo_mode ? COL_CYAN : COL_BORDER);
    gfx_text_center(fb, 209, 49, st->demo_mode ? "ACTIVO" : "OFF",
                    st->demo_mode ? COL_BG : COL_MUTED, 1);

    gfx_fill_rect(fb, 8, 74, 240, 28, COL_CARD);
    gfx_rect(fb, 8, 74, 240, 28, COL_DIM);
    gfx_text(fb, 16, 84, "SHIFT RPM", COL_WHITE, 1);
    gfx_fill_rect(fb, 134, 79, 24, 18, COL_CARD_DARK);
    gfx_rect(fb, 134, 79, 24, 18, COL_BORDER);
    gfx_text_center(fb, 146, 85, "-", COL_WHITE, 1);

    snprintf(buf, sizeof(buf), "%u", (unsigned)st->shift_rpm);
    gfx_text_center(fb, 186, 85, buf, COL_AMBER, 1);

    gfx_fill_rect(fb, 216, 79, 24, 18, COL_CARD_DARK);
    gfx_rect(fb, 216, 79, 24, 18, COL_BORDER);
    gfx_text_center(fb, 228, 85, "+", COL_WHITE, 1);

    gfx_fill_rect(fb, 8, 110, 240, 34, COL_CARD_DARK);
    gfx_rect(fb, 8, 110, 240, 34, COL_DIM);
    gfx_text(fb, 14, 116, st->wifi_debug[0] ? st->wifi_debug : "WIFI: MODO DEMO", COL_CYAN, 1);

    char elm_buf[36];
    uint16_t elm_c = COL_MUTED;
    if (st->conn == CONN_OK) {
        snprintf(elm_buf, sizeof(elm_buf), "ELM327: CONECTADO");
        elm_c = COL_GREEN;
    } else if (st->conn == CONN_WIFI_ONLY) {
        char safe_msg[20];
        memcpy(safe_msg, st->pkt.elm_msg, sizeof(safe_msg) - 1);
        safe_msg[sizeof(safe_msg) - 1] = '\0';
        if (st->pkt.seq == 0) {
            snprintf(elm_buf, sizeof(elm_buf), "ELM327: ESPERANDO ESP32");
            elm_c = COL_AMBER;
        } else {
            switch (st->pkt.elm_state) {
                case ELM_ST_SCAN:
                    snprintf(elm_buf, sizeof(elm_buf), "ELM: %s", safe_msg[0] ? safe_msg : "BUSCANDO OBDII");
                    elm_c = COL_AMBER;
                    break;
                case ELM_ST_CONNECTING:
                    snprintf(elm_buf, sizeof(elm_buf), "BT: %s", safe_msg[0] ? safe_msg : "CONECTANDO...");
                    elm_c = COL_CYAN;
                    break;
                case ELM_ST_BT_FAIL:
                    snprintf(elm_buf, sizeof(elm_buf), "BT ERR: %s", safe_msg[0] ? safe_msg : "PIN/SPP");
                    elm_c = COL_RED;
                    break;
                case ELM_ST_INIT:
                    snprintf(elm_buf, sizeof(elm_buf), "INIT: %s", safe_msg[0] ? safe_msg : "ATZ...");
                    elm_c = COL_CYAN;
                    break;
                case ELM_ST_NO_ECU:
                    snprintf(elm_buf, sizeof(elm_buf), "SIN ECU: %s", safe_msg[0] ? safe_msg : "NO DATA");
                    elm_c = COL_RED;
                    break;
                default:
                    snprintf(elm_buf, sizeof(elm_buf), "ELM327: %s", safe_msg[0] ? safe_msg : "BUSCANDO");
                    elm_c = COL_AMBER;
                    break;
            }
        }
    } else {
        snprintf(elm_buf, sizeof(elm_buf), "ELM327: --");
        elm_c = COL_MUTED;
    }
    gfx_text(fb, 14, 129, elm_buf, elm_c, 1);

    gfx_fill_rect(fb, 8, 152, 240, 28, COL_CARD);
    gfx_rect(fb, 8, 152, 240, 28, COL_CYAN);
    gfx_text_center(fb, 128, 162, "RECONECTAR WIFI ESP32", COL_WHITE, 1);
}

void ui_render(const AppState *st, uint16_t *fb_top, uint16_t *fb_bot) {
    // On TAB_MAPA, refresh top screen at 20 Hz to give maximum ARM9 CPU headroom to the 60 FPS minimap
    if (st->tab != TAB_MAPA || (st->frame % 3) == 0) {
        if (st->tab == TAB_MAPA || st->tab == TAB_GRAL || st->tab == TAB_CYL || st->tab == TAB_DTC) {
            render_top_yaris(st, fb_top);
        } else {
            render_top_dash(st, fb_top);
        }
    }

    gfx_clear(fb_bot, COL_BG);
    render_tabs(st, fb_bot);

    switch (st->tab) {
        case TAB_MAPA:  minimap_render(st, fb_bot);     break;
        case TAB_GRAL:  render_bot_general(st, fb_bot); break;
        case TAB_TACO:  render_bot_dash(st, fb_bot);    break;
        case TAB_CYL:   render_bot_cyl(st, fb_bot);     break;
        case TAB_DTC:   render_bot_dtc(st, fb_bot);     break;
        case TAB_SETUP: render_bot_setup(st, fb_bot);   break;
        default: break;
    }
}

static bool hit(int tx, int ty, int x, int y, int w, int h) {
    return tx >= x && tx < x + w && ty >= y && ty < y + h;
}

UiAction ui_handle_touch(AppState *st, int tx, int ty) {
    for (int i = 0; i < TAB_COUNT; i++) {
        if (hit(tx, ty, 4 + i * 42, 6, 40, 22)) {
            st->tab = (UiTab)i;
            return ACTION_NONE;
        }
    }

    if (st->tab == TAB_MAPA) {
        // Zoom + / - touch buttons on bottom-right
        if (hit(tx, ty, 230, 143, 18, 18)) {
            minimap_zoom_in(st);
            return ACTION_NONE;
        }
        if (hit(tx, ty, 230, 165, 18, 18)) {
            minimap_zoom_out(st);
            return ACTION_NONE;
        }
        // Tap top-left compass to toggle Heading-Up (NFS) vs North-Up
        if (hit(tx, ty, 6, 34, 28, 28)) {
            st->map_heading_up = !st->map_heading_up;
            return ACTION_NONE;
        }
        // Tap top-right GPS pill to re-enable Auto-Zoom
        if (hit(tx, ty, 196, 34, 54, 18)) {
            st->map_auto_zoom = true;
            return ACTION_NONE;
        }
    } else if (st->tab == TAB_TACO) {
        if (hit(tx, ty, 158, 154, 90, 26)) {
            return ACTION_RECONNECT;
        }
    } else if (st->tab == TAB_SETUP) {
        if (hit(tx, ty, 178, 43, 62, 18)) {
            return ACTION_TOGGLE_DEMO;
        }
        if (hit(tx, ty, 134, 79, 24, 18)) {
            if (st->shift_rpm > 4000) st->shift_rpm -= 200;
        }
        if (hit(tx, ty, 216, 79, 24, 18)) {
            if (st->shift_rpm < 7800) st->shift_rpm += 200;
        }
        if (hit(tx, ty, 8, 152, 240, 28)) {
            return ACTION_RECONNECT;
        }
    }
    return ACTION_NONE;
}
