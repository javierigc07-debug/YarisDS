#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "../../shared/yaris_packet.h"

typedef enum {
    TAB_MAPA  = 0,  // Main Yaris dash on top + NFS Most Wanted Valencia minimap on bottom
    TAB_GRAL  = 1,  // Main Yaris dash on top + all car stats on bottom
    TAB_TACO  = 2,  // Circular 0-8k RPM tach on top + session peaks on bottom
    TAB_CYL   = 3,  // Blue Yaris + speed panel + temp on top + CIL 1-4 on bottom
    TAB_DTC   = 4,  // Blue Yaris on top + DTC list on bottom
    TAB_SETUP = 5,  // Tach on top + Demo/Shift/WiFi settings on bottom
    TAB_COUNT = 6
} UiTab;

typedef enum {
    CONN_DISCONNECTED = 0,
    CONN_CONNECTING   = 1,
    CONN_WIFI_ONLY    = 2,  // Connected to ESP32 AP, waiting for OBD
    CONN_OK           = 3,  // Receiving live OBD data
    CONN_DEMO         = 4
} ConnState;

typedef struct {
    UiTab     tab;
    ConnState conn;
    bool      demo_mode;
    uint16_t  shift_rpm;

    // Session peaks
    uint16_t  max_rpm;
    uint8_t   max_speed;
    int16_t   max_coolant;

    // Frame counter for animations / shift flash
    uint32_t  frame;
    uint32_t  last_pkt_frame;

    // Wi-Fi diagnostic status string shown in SETUP
    char      wifi_debug[32];

    // NFS Most Wanted Minimap state (Valencia, Venezuela)
    int16_t   map_x_m;
    int16_t   map_y_m;
    uint16_t  map_heading_deg10;
    int16_t   map_zoom_q12;
    int16_t   map_manual_zoom_q12;
    bool      map_auto_zoom;
    bool      map_heading_up;

    // Latest telemetry
    YarisPacket pkt;
} AppState;

typedef enum {
    ACTION_NONE = 0,
    ACTION_RECONNECT,
    ACTION_TOGGLE_DEMO
} UiAction;

void ui_init(AppState *st);
void ui_update_peaks(AppState *st);
UiAction ui_handle_touch(AppState *st, int tx, int ty);
void ui_render(const AppState *st, uint16_t *fb_top, uint16_t *fb_bot);
