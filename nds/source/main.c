#include <nds.h>
#include <wfc.h>
#include <dswifi9.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "ui.h"
#include "minimap.h"

static uint16_t fb_top[SCREEN_W * SCREEN_H];
static uint16_t fb_bot[SCREEN_W * SCREEN_H];

static int udp_sock = -1;
static struct sockaddr_in esp_addr;
static bool wifi_inited = false;
static bool wifi_scanning = false;
static bool wifi_connecting = false;
static uint32_t wifi_retry_frame = 0;

// Must live in main RAM (not DTCM stack) for Calico WFC
static WlanAuthData s_auth;
static WlanBssDesc  s_target_ap;
static const WlanBssScanFilter s_scan_filter = {
    .channel_mask = UINT32_MAX,
    .target_bssid = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
};

static void net_close_socket(void) {
    if (udp_sock >= 0) {
        closesocket(udp_sock);
        udp_sock = -1;
    }
}

static void net_open_socket(void) {
    net_close_socket();
    udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_sock < 0) return;

    // dswifi9 (sgIP) uses ioctl(FIONBIO), not fcntl(O_NONBLOCK)
    int nb = 1;
    ioctl(udp_sock, FIONBIO, &nb);

    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_port = htons(YARIS_UDP_PORT);
    local.sin_addr.s_addr = INADDR_ANY;
    bind(udp_sock, (struct sockaddr *)&local, sizeof(local));

    memset(&esp_addr, 0, sizeof(esp_addr));
    esp_addr.sin_family = AF_INET;
    esp_addr.sin_port = htons(YARIS_UDP_PORT);
    esp_addr.sin_addr.s_addr = inet_addr(YARIS_ESP32_IP);
}

static void reset_live_state(AppState *st) {
    memset(&st->pkt, 0, sizeof(st->pkt));
    st->max_rpm = 0;
    st->max_speed = 0;
    st->max_coolant = 0;
}

static void wifi_start_connect(AppState *st) {
    reset_live_state(st);
    if (!wifi_inited) {
        if (!Wifi_InitDefault(INIT_ONLY)) {
            st->conn = CONN_DISCONNECTED;
            snprintf(st->wifi_debug, sizeof(st->wifi_debug), "WIFI: ERROR INIT");
            return;
        }
        wifi_inited = true;
    } else if (wfcGetStatus() == WfcStatus_Connected) {
        // Already connected to YarisDS AP! Keep connection alive.
        if (udp_sock < 0) net_open_socket();
        st->conn = CONN_WIFI_ONLY;
        return;
    } else if (wfcGetStatus() != WfcStatus_Disconnected) {
        Wifi_DisconnectAP();
    }
    net_close_socket();

    wifi_connecting = false;
    wifi_scanning = wfcBeginScan(&s_scan_filter);
    wifi_retry_frame = st->frame;
    if (!st->demo_mode) {
        st->conn = wifi_scanning ? CONN_CONNECTING : CONN_DISCONNECTED;
        snprintf(st->wifi_debug, sizeof(st->wifi_debug),
                 wifi_scanning ? "WIFI: ESCANEANDO..." : "WIFI: REINTENTANDO...");
    }
}

static void wifi_poll(AppState *st) {
    if (st->demo_mode) {
        st->conn = CONN_DEMO;
        snprintf(st->wifi_debug, sizeof(st->wifi_debug), "WIFI: MODO DEMO");
        return;
    }

    if (wifi_scanning) {
        unsigned count = 0;
        WlanBssDesc *list = wfcGetScanBssList(&count);
        if (list) {
            wifi_scanning = false;
            bool found = false;
            size_t target_len = strlen(YARIS_WIFI_SSID);
            for (unsigned i = 0; i < count; i++) {
                if (list[i].ssid_len == target_len &&
                    memcmp(list[i].ssid, YARIS_WIFI_SSID, target_len) == 0) {
                    s_target_ap = list[i];
                    s_target_ap.auth_type = WlanBssAuthType_Open;
                    memset(&s_auth, 0, sizeof(s_auth));
                    found = true;
                    break;
                }
            }
            if (found && wfcBeginConnect(&s_target_ap, &s_auth)) {
                wifi_connecting = true;
                st->conn = CONN_CONNECTING;
                snprintf(st->wifi_debug, sizeof(st->wifi_debug), "WIFI: CONECTANDO...");
            } else {
                st->conn = CONN_DISCONNECTED;
                wifi_retry_frame = st->frame;
                snprintf(st->wifi_debug, sizeof(st->wifi_debug),
                         found ? "WIFI: FALLO CONECTAR" : "NO VE YarisDS (%u AP)", count);
            }
        } else if (wfcGetStatus() == WfcStatus_Disconnected && (st->frame - wifi_retry_frame) > 60) {
            // Scan finished with 0 APs or aborted; unlock retry
            wifi_scanning = false;
            st->conn = CONN_DISCONNECTED;
            wifi_retry_frame = st->frame;
            snprintf(st->wifi_debug, sizeof(st->wifi_debug), "NO VE REDES (0 AP)");
        }
        return;
    }

    WfcStatus wst = wfcGetStatus();
    if (wst == WfcStatus_Connected) {
        if (wifi_connecting || udp_sock < 0) {
            wifi_connecting = false;
            net_open_socket();
            st->conn = CONN_WIFI_ONLY;
            struct in_addr gw, sn, d1, d2;
            struct in_addr ip = wfcGetIPConfig(&gw, &sn, &d1, &d2);
            unsigned long ipu = ip.s_addr;
            snprintf(st->wifi_debug, sizeof(st->wifi_debug), "IP: %lu.%lu.%lu.%lu",
                     ipu & 0xFF, (ipu >> 8) & 0xFF, (ipu >> 16) & 0xFF, (ipu >> 24) & 0xFF);
        }
    } else if (wst == WfcStatus_Disconnected) {
        wifi_connecting = false;
        st->conn = CONN_DISCONNECTED;
        if ((st->frame - wifi_retry_frame) >= 240) {
            wifi_start_connect(st);
        }
        return;
    } else {
        st->conn = CONN_CONNECTING;
        snprintf(st->wifi_debug, sizeof(st->wifi_debug),
                 wst == WfcStatus_AcquiringIP ? "WIFI: OBTENIENDO IP..." : "WIFI: ASOCIANDO...");
        return;
    }

    if (udp_sock < 0) return;

    // Periodic hello ping to ESP32 so it knows our IP
    if ((st->frame % 60) == 0) {
        const char hi[2] = { 'Y', 'D' };
        sendto(udp_sock, hi, sizeof(hi), 0, (struct sockaddr *)&esp_addr, sizeof(esp_addr));
    }

    // Drain latest UDP packets using recvfrom() (required by dswifi9 sgIP for UDP)
    YarisPacket rx;
    for (int tries = 0; tries < 8; tries++) {
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(udp_sock, &rx, sizeof(rx), 0, (struct sockaddr *)&from, &fromlen);
        if (n == (int)sizeof(YarisPacket) &&
            rx.magic == YARIS_PACKET_MAGIC &&
            rx.version == YARIS_PACKET_VER) {
            st->pkt = rx;
            st->last_pkt_frame = st->frame;
            st->conn = (rx.flags & YF_OBD_CONNECTED) ? CONN_OK : CONN_WIFI_ONLY;
            ui_update_peaks(st);
        } else {
            break;
        }
    }

    // Timeout check (~3 seconds without packets)
    if (st->conn == CONN_OK && (st->frame - st->last_pkt_frame) > 180) {
        st->conn = CONN_WIFI_ONLY;
    }
}

static void demo_update(AppState *st) {
    float t = (float)st->frame * 0.03f;
    YarisPacket *p = &st->pkt;

    p->magic = YARIS_PACKET_MAGIC;
    p->version = YARIS_PACKET_VER;
    p->flags = YF_OBD_CONNECTED | YF_DEMO_MODE;
    p->seq = st->frame;

    // Smooth simulated Yaris driving cycle (up to 8000 RPM)
    float wave = 0.5f + 0.5f * sinf(t * 0.7f);
    p->rpm = (uint16_t)(850.0f + wave * 3600.0f + 220.0f * sinf(t * 2.3f));
    p->speed_kmh = (uint8_t)(20.0f + wave * 82.0f);
    p->coolant_c = (int16_t)(86 + (int)(4.0f * sinf(t * 0.25f)));
    p->iat_c = 31;
    p->throttle_pct = (uint8_t)(12.0f + wave * 48.0f);
    p->engine_load = (uint8_t)(22.0f + wave * 42.0f);
    p->maf_x10 = (uint16_t)(18 + (int)(wave * 48.0f));
    p->stft_x10 = (int16_t)(15 + (int)(12.0f * sinf(t * 0.9f)));
    p->ltft_x10 = 20;
    p->batt_mv = 13800;
    p->l100_x10 = (uint16_t)(54 + (int)(wave * 24.0f));

    p->misfire[0] = 0; p->cyl_status[0] = CYL_OK;
    p->misfire[1] = 0; p->cyl_status[1] = CYL_OK;
    p->misfire[2] = 2; p->cyl_status[2] = CYL_WARN;
    p->misfire[3] = 0; p->cyl_status[3] = CYL_OK;
    p->dtc_count = 0;
    p->dtc_pending = 0;

    ui_update_peaks(st);
}

int main(void) {
    // Configure both screens for 16-bit RGB555 direct bitmap mode (256x192)
    videoSetMode(MODE_5_2D);
    videoSetModeSub(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG);
    vramSetBankC(VRAM_C_SUB_BG);

    int bg_top = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    int bg_bot = bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    uint16_t *vram_top = bgGetGfxPtr(bg_top);
    uint16_t *vram_bot = bgGetGfxPtr(bg_bot);

    AppState st;
    ui_init(&st);
    // Starts in Demo Mode so you can test immediately on your R4!
    // Tap SETUP -> MODO DEMO OFF (or press START) to connect to ESP32 Wi-Fi.
    st.demo_mode = true;
    st.conn = CONN_DEMO;

    while (pmMainLoop()) {
        scanKeys();
        uint32_t down = keysDown();

        if (down & (KEY_RIGHT | KEY_R)) {
            st.tab = (UiTab)((st.tab + 1) % TAB_COUNT);
        }
        if (down & (KEY_LEFT | KEY_L)) {
            st.tab = (UiTab)((st.tab + TAB_COUNT - 1) % TAB_COUNT);
        }
        if (down & KEY_START) {
            st.demo_mode = !st.demo_mode;
            if (!st.demo_mode) wifi_start_connect(&st);
        }
        if (st.tab == TAB_MAPA) {
            if (down & KEY_UP)     minimap_zoom_in(&st);
            if (down & KEY_DOWN)   minimap_zoom_out(&st);
            if (down & KEY_SELECT) st.map_auto_zoom = !st.map_auto_zoom;
            if (down & KEY_Y)      st.map_heading_up = !st.map_heading_up;
        }

        if (down & KEY_TOUCH) {
            touchPosition tp;
            touchRead(&tp);
            UiAction act = ui_handle_touch(&st, tp.px, tp.py);
            if (act == ACTION_RECONNECT) {
                st.demo_mode = false;
                wifi_start_connect(&st);
            } else if (act == ACTION_TOGGLE_DEMO) {
                st.demo_mode = !st.demo_mode;
                if (!st.demo_mode) wifi_start_connect(&st);
            }
        }

        if (st.demo_mode) {
            demo_update(&st);
        } else {
            wifi_poll(&st);
        }
        minimap_update(&st);

        ui_render(&st, fb_top, fb_bot);

        swiWaitForVBlank();
        dmaCopy(fb_top, vram_top, sizeof(fb_top));
        dmaCopy(fb_bot, vram_bot, sizeof(fb_bot));
        st.frame++;
    }

    return 0;
}
