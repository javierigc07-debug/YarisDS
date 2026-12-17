#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <BluetoothSerial.h>
#include <Preferences.h>
#include <esp_wifi.h>
#include <esp_ota_ops.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>

#include "yaris_packet.h"

// ── User Configuration ──────────────────────────────────────────────────────
static const char *ELM_BT_NAME  = "OBDII";   // Primary Bluetooth name of ELM327
static const char *ELM_BT_PINS[] = { "1234", "0000" };
static uint8_t pin_idx = 0;

static const uint32_t BT_RETRY_MS        = 20000; // 20s between BT scans so Wi-Fi/GPS stays silky smooth
static const uint32_t CMD_TIMEOUT_MS     = 1200;
static const uint32_t DIAG_INTERVAL_MS   = 30000; // Auto-scan cylinders + DTCs every 30s
static const uint32_t UDP_SEND_MS        = 50;    // 20 Hz UDP stream to DS Lite for smooth GPS/RPM
static const size_t   LOG_MAX_BYTES      = 2800;  // Fits cleanly in NVS "yarisds"

BluetoothSerial SerialBT;
Preferences prefs;
WiFiUDP udp;
WiFiServer http_srv(80);
IPAddress ds_ip(192, 168, 4, 255); // Broadcast until DS sends 'YD' hello
uint16_t  ds_port = YARIS_UDP_PORT;

static YarisPacket pkt;
static String log_buf;
static String prev_boot_log;
static bool log_dirty = false;
static uint32_t last_log_save_ms = 0;

static void ylog(const char *fmt, ...) {
    char msg[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    char line[184];
    snprintf(line, sizeof(line), "[%lus] %s\n", (unsigned long)(millis() / 1000), msg);
    Serial.print(line);

    log_buf += line;
    if (log_buf.length() > LOG_MAX_BYTES) {
        int cut = log_buf.indexOf('\n', log_buf.length() - LOG_MAX_BYTES + 200);
        if (cut > 0) log_buf = log_buf.substring(cut + 1);
        else log_buf = log_buf.substring(log_buf.length() - LOG_MAX_BYTES);
    }
    log_dirty = true;
}

static void log_save_nvs(bool force = false) {
    if (!log_dirty) return;
    if (!force && (millis() - last_log_save_ms < 4000)) return;
    if (prefs.begin("yarisds", false)) {
        prefs.putString("log", log_buf);
        prefs.end();
        log_dirty = false;
        last_log_save_ms = millis();
    }
}

static void handle_http() {
    WiFiClient client = http_srv.available();
    if (!client) return;
    uint32_t t0 = millis();
    while (client.connected() && !client.available() && millis() - t0 < 150) {
        delay(2);
    }
    while (client.available()) client.read();

    client.println("HTTP/1.1 200 OK");
    client.println("Content-Type: text/plain; charset=utf-8");
    client.println("Connection: close");
    client.println();
    client.printf("=== YarisDS Bridge Log (uptime %lus) ===\n", (unsigned long)(millis() / 1000));
    client.printf("ELM state=%u msg='%s' bt_seen=%u obd_ok=%d\n",
                  pkt.elm_state, pkt.elm_msg, pkt.bt_seen, (pkt.flags & YF_OBD_CONNECTED) ? 1 : 0);
    client.printf("RPM=%u SPD=%u COOL=%dC BATT=%.1fV\n\n",
                  pkt.rpm, pkt.speed_kmh, pkt.coolant_c, pkt.batt_mv / 1000.0f);
    client.println("--- SESION ACTUAL ---");
    client.print(log_buf);
    if (prev_boot_log.length() > 0) {
        client.println("\n--- SESION ANTERIOR (NVS) ---");
        client.print(prev_boot_log);
    }
    client.stop();
}

static bool elm_at_done = false;
static bool elm_ready = false;
static bool elm_fast_can = false;
static uint8_t ecu_fail_streak = 0;
static bool has_saved_mac = false;
static uint8_t saved_mac[6] = {0};
static uint8_t saved_mac_fails = 0;
static uint32_t last_bt_try = 0;
static uint32_t last_ecu_try = 0;
static uint32_t last_diag_ms = 0;
static uint32_t last_udp_ms = 0;
static uint32_t last_ds_seen_ms = 0;
static uint32_t last_gps_ms = 0;
static uint8_t slow_idx = 0;

static void handle_udp();
static void update_status_led();
static void dualboot_poll();

static void set_elm_status(uint8_t state, const char *msg) {
    pkt.elm_state = state;
    memset(pkt.elm_msg, 0, sizeof(pkt.elm_msg));
    if (msg && msg[0]) {
        strncpy(pkt.elm_msg, msg, sizeof(pkt.elm_msg) - 1);
    }
    // Force immediate UDP push so DS Lite sees live stage transitions
    last_udp_ms = 0;
    handle_udp();
}

static void wait_with_udp(uint32_t ms) {
    uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        dualboot_poll();
        handle_udp();
        update_status_led();
        delay(15);
    }
}

// ── Hex & String Helpers ────────────────────────────────────────────────────

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int hex_byte(const String &s, int idx) {
    if (idx + 1 >= (int)s.length()) return -1;
    int h = hex_val(s[idx]);
    int l = hex_val(s[idx + 1]);
    if (h < 0 || l < 0) return -1;
    return (h << 4) | l;
}

static String strip_clean(const String &raw) {
    String out;
    out.reserve(raw.length());
    for (size_t i = 0; i < raw.length(); i++) {
        char c = raw[i];
        if (c != ' ' && c != '\r' && c != '\n' && c != '>') {
            out += (char)toupper((unsigned char)c);
        }
    }
    return out;
}

static bool is_no_data(const String &raw) {
    String u = raw;
    u.toUpperCase();
    return u.length() == 0 ||
           u.indexOf("NO DATA") >= 0 ||
           u.indexOf("UNABLE") >= 0 ||
           u.indexOf("ERROR") >= 0 ||
           u.indexOf("STOPPED") >= 0 ||
           u == "?";
}

// ── ELM327 Command Transport ────────────────────────────────────────────────

static String elm_cmd(const char *cmd, uint32_t timeout_ms = CMD_TIMEOUT_MS) {
    if (!SerialBT.connected()) return "";
    while (SerialBT.available()) SerialBT.read(); // flush stale bytes

    SerialBT.print(cmd);
    SerialBT.print('\r');

    String resp;
    resp.reserve(128);
    uint32_t t0 = millis();
    while (millis() - t0 < timeout_ms) {
        while (SerialBT.available()) {
            char c = (char)SerialBT.read();
            if (c == '>') return resp;
            resp += c;
        }
        handle_udp();
        delay(2);
    }
    return resp;
}

static bool elm_run_at_setup() {
    ylog("[ELM] Waiting 1500ms for ELM327 to settle...");
    set_elm_status(ELM_ST_INIT, "ESPERANDO ELM...");
    wait_with_udp(1500);
    if (!SerialBT.connected()) {
        ylog("[ELM] BT dropped during settle wait");
        log_save_nvs(true);
        return false;
    }

    ylog("[ELM] Running AT init sequence...");
    const char *seq[] = { "ATZ", "ATE0", "ATL0", "ATH1", "ATS0", "ATAT2", "ATSP0" };
    bool got_any = false;
    for (int i = 0; i < 7; i++) {
        if (!SerialBT.connected()) {
            ylog("[ELM] BT dropped on %s", seq[i]);
            log_save_nvs(true);
            return false;
        }
        set_elm_status(ELM_ST_INIT, seq[i]);
        String r = elm_cmd(seq[i], i == 0 ? 3000 : 1500);
        String cl = strip_clean(r);
        ylog("[ELM] %s -> '%s'", seq[i], cl.c_str());
        if (cl.length() > 0) got_any = true;
        wait_with_udp(i == 0 ? 600 : 300);
    }
    log_save_nvs(true);
    return got_any;
}

static bool parse_rpm(const String &raw, uint16_t &val);

static void detect_fast_can() {
    uint16_t u16 = 0;
    elm_fast_can = parse_rpm(elm_cmd("010C1", 400), u16);
    ylog("[ECU] Fast CAN 1-resp mode: %s", elm_fast_can ? "ON" : "OFF");
}

static bool elm_check_ecu() {
    if (!SerialBT.connected()) return false;
    set_elm_status(ELM_ST_INIT, "BUSCANDO ECU...");

    // 1. Try auto protocol (ATSP0)
    String check = elm_cmd("0100", 6000);
    String clean = strip_clean(check);
    ylog("[ECU] 0100 (ATSP0) -> '%s'", clean.c_str());
    if (!is_no_data(check) && clean.indexOf("4100") >= 0) {
        detect_fast_can();
        ecu_fail_streak = 0;
        set_elm_status(ELM_ST_OK, "ECU OK");
        log_save_nvs(true);
        return true;
    }

    // 2. Toyota Yaris 2NZ-FE native CAN 11-bit 500kbaud fallback (ATSP6)
    set_elm_status(ELM_ST_INIT, "PROBANDO CAN...");
    String sp6 = strip_clean(elm_cmd("ATSP6", 1200));
    wait_with_udp(200);
    String chk6 = elm_cmd("0100", 4000);
    String cl6 = strip_clean(chk6);
    ylog("[ECU] ATSP6->'%s' 0100->'%s'", sp6.c_str(), cl6.c_str());
    if (!is_no_data(chk6) && cl6.indexOf("4100") >= 0) {
        detect_fast_can();
        ecu_fail_streak = 0;
        set_elm_status(ELM_ST_OK, "ECU CAN OK");
        log_save_nvs(true);
        return true;
    }

    // 3. Direct RPM fallback (010C)
    String rpm_chk = elm_cmd("010C", 2500);
    String rpm_cl = strip_clean(rpm_chk);
    ylog("[ECU] 010C -> '%s'", rpm_cl.c_str());
    if (!is_no_data(rpm_chk) && rpm_cl.indexOf("410C") >= 0) {
        detect_fast_can();
        ecu_fail_streak = 0;
        set_elm_status(ELM_ST_OK, "ECU OK");
        log_save_nvs(true);
        return true;
    }

    // Restore ATSP0 for next retry and report raw reason to DS Lite
    elm_cmd("ATSP0", 1000);
    String reason = cl6.length() > 0 ? cl6 : (clean.length() > 0 ? clean : String("SIN RESP"));
    if (reason.length() > 18) reason = reason.substring(0, 18);
    set_elm_status(ELM_ST_NO_ECU, reason.c_str());
    log_save_nvs(true);
    return false;
}

// ── Mode 01 PID Parsers (matching YarisDiag OBDProtocol.kt) ─────────────────

static int find_pid_hex(const String &raw, const char *prefix, String &out) {
    String clean = strip_clean(raw);
    int idx = clean.indexOf(prefix);
    if (idx < 0) return -1;
    out = clean.substring(idx + (int)strlen(prefix));
    return (int)out.length();
}

static bool parse_rpm(const String &raw, uint16_t &val) {
    String d;
    if (find_pid_hex(raw, "410C", d) < 4) return false;
    int a = hex_byte(d, 0), b = hex_byte(d, 2);
    if (a < 0 || b < 0) return false;
    val = (uint16_t)((a * 256 + b) / 4);
    return true;
}

static bool parse_u8_pid(const String &raw, const char *prefix, uint8_t &val) {
    String d;
    if (find_pid_hex(raw, prefix, d) < 2) return false;
    int a = hex_byte(d, 0);
    if (a < 0) return false;
    val = (uint8_t)a;
    return true;
}

static bool parse_maf_x10(const String &raw, uint16_t &val) {
    String d;
    if (find_pid_hex(raw, "4110", d) < 4) return false;
    int a = hex_byte(d, 0), b = hex_byte(d, 2);
    if (a < 0 || b < 0) return false;
    // MAF = (A*256+B)/100.0 g/s -> *10 = (A*256+B)/10
    val = (uint16_t)((a * 256 + b + 5) / 10);
    return true;
}

static bool parse_batt_mv(const String &raw, uint16_t &mv) {
    // ATRV returns e.g. "13.8V" (may have leading text/newlines)
    int dot = raw.indexOf('.');
    if (dot <= 0) return false;
    int start = dot - 1;
    while (start > 0 && isdigit((unsigned char)raw[start - 1])) start--;
    float v = raw.substring(start).toFloat();
    if (v < 5.0f || v > 20.0f) return false;
    mv = (uint16_t)(v * 1000.0f + 0.5f);
    return true;
}

// ── CAN ISO-TP Reassembly (ATH1, header 7E8..7EF) ───────────────────────────

static String extract_can_payload(const String &raw) {
    String out;
    int start = 0;
    while (start < (int)raw.length()) {
        int end = raw.indexOf('\r', start);
        if (end < 0) end = raw.indexOf('\n', start);
        if (end < 0) end = raw.length();
        String line = strip_clean(raw.substring(start, end));
        start = end + 1;

        if (line.length() < 6) continue;
        if (line[0] != '7' || line[1] != 'E') continue;
        char h3 = line[2];
        if (!((h3 >= '8' && h3 <= '9') || (h3 >= 'A' && h3 <= 'F'))) continue;

        String body = line.substring(3);
        if (body[0] == '0' && body.length() >= 4) {
            int len = hex_val(body[1]);
            if (len > 0) {
                int take = min((int)body.length() - 2, len * 2);
                out += body.substring(2, 2 + take);
            }
        } else if (body[0] == '1' && body.length() > 4) {
            out += body.substring(4);
        } else if (body[0] == '2' && body.length() > 2) {
            out += body.substring(2);
        }
    }
    return out;
}

static void format_dtc(int b1, int b2, char out[6]) {
    static const char PFX[4] = { 'P', 'C', 'B', 'U' };
    out[0] = PFX[(b1 >> 6) & 3];
    snprintf(out + 1, 5, "%02X%02X", b1 & 0x3F, b2 & 0xFF);
}

static void add_dtc_unique(const char code[6], bool pending) {
    for (int i = 0; i < pkt.dtc_count; i++) {
        if (strcmp(pkt.dtcs[i], code) == 0) return;
    }
    if (pkt.dtc_count >= YARIS_MAX_DTCS) return;
    uint8_t idx = pkt.dtc_count++;
    memcpy(pkt.dtcs[idx], code, 6);
    if (pending) pkt.dtc_pending |= (uint8_t)(1u << idx);
}

static void parse_dtcs_into_pkt(const String &raw, bool pending) {
    if (is_no_data(raw)) return;
    String can = extract_can_payload(raw);
    if (can.length() >= 4 && (can.startsWith("43") || can.startsWith("47"))) {
        int n = hex_byte(can, 2);
        int i = 4;
        for (int c = 0; c < n && i + 4 <= (int)can.length(); c++, i += 4) {
            int b1 = hex_byte(can, i), b2 = hex_byte(can, i + 2);
            if (b1 > 0 || b2 > 0) {
                char code[6];
                format_dtc(b1, b2, code);
                add_dtc_unique(code, pending);
            }
        }
        return;
    }
    // Non-CAN fallback
    String clean = strip_clean(raw);
    const char *pfx = pending ? "47" : "43";
    int idx = clean.indexOf(pfx);
    if (idx < 0) return;
    for (int i = idx + 2; i + 4 <= (int)clean.length(); i += 4) {
        int b1 = hex_byte(clean, i), b2 = hex_byte(clean, i + 2);
        if (b1 <= 0 && b2 <= 0) break;
        char code[6];
        format_dtc(b1, b2, code);
        add_dtc_unique(code, pending);
    }
}

static bool parse_misfire_count(const String &raw, uint16_t &count_out) {
    if (is_no_data(raw)) return false;
    String can = extract_can_payload(raw);
    if (can.length() >= 20 && can.startsWith("46")) {
        // CAN Mode 06: 46 MID [TID(2) UASID(2) VAL(4) MIN(4) MAX(4)]...
        bool has_fb = false;
        uint16_t fb_val = 0;
        for (int i = 4; i + 16 <= (int)can.length(); i += 16) {
            int tid = hex_byte(can, i);
            int vh = hex_byte(can, i + 4), vl = hex_byte(can, i + 6);
            if (tid < 0 || vh < 0 || vl < 0) continue;
            uint16_t v = (uint16_t)((vh << 8) | vl);
            if (tid == 0x0C) { count_out = v; return true; }
            if (tid == 0x0B && !has_fb) { fb_val = v; has_fb = true; }
        }
        if (has_fb) { count_out = fb_val; return true; }
    }
    return false;
}

static void poll_diagnostics() {
    pkt.dtc_count = 0;
    pkt.dtc_pending = 0;
    parse_dtcs_into_pkt(elm_cmd("03", 1500), false);
    parse_dtcs_into_pkt(elm_cmd("07", 1500), true);

    static const char *MISF_CMDS[4] = { "06 A1", "06 A2", "06 A3", "06 A4" };
    for (int c = 0; c < 4; c++) {
        uint16_t cnt = 0;
        bool ok = parse_misfire_count(elm_cmd(MISF_CMDS[c], 1500), cnt);
        char p030x[6];
        snprintf(p030x, sizeof(p030x), "P030%d", c + 1);
        bool has_dtc = false;
        for (int d = 0; d < pkt.dtc_count; d++) {
            if (strcmp(pkt.dtcs[d], p030x) == 0) has_dtc = true;
        }
        if (ok) pkt.misfire[c] = cnt;
        if (has_dtc || (ok && cnt > 5))      pkt.cyl_status[c] = CYL_FAULT;
        else if (ok && cnt >= 1)             pkt.cyl_status[c] = CYL_WARN;
        else if (ok)                         pkt.cyl_status[c] = CYL_OK;
        else                                 pkt.cyl_status[c] = CYL_UNKNOWN;
    }
}

// ── Live Polling Loop ───────────────────────────────────────────────────────

static void poll_fast_pids() {
    uint16_t u16 = 0;
    uint8_t u8 = 0;

    if (parse_rpm(elm_cmd(elm_fast_can ? "010C1" : "010C", 400), u16)) {
        pkt.rpm = u16;
        ecu_fail_streak = 0;
    } else {
        if (++ecu_fail_streak >= 10) {
            ylog("[ECU] Lost ECU response (ignition off?), retrying...");
            pkt.rpm = 0;
            pkt.speed_kmh = 0;
            elm_ready = false;
            ecu_fail_streak = 0;
            set_elm_status(ELM_ST_NO_ECU, "ECU APAGADA");
            return;
        }
    }
    if (parse_u8_pid(elm_cmd(elm_fast_can ? "010D1" : "010D", 400), "410D", u8)) pkt.speed_kmh = u8;
    if (parse_u8_pid(elm_cmd(elm_fast_can ? "01111" : "0111", 400), "4111", u8)) pkt.throttle_pct = (uint8_t)((u8 * 100u) / 255u);
    if (parse_u8_pid(elm_cmd(elm_fast_can ? "01041" : "0104", 400), "4104", u8)) pkt.engine_load  = (uint8_t)((u8 * 100u) / 255u);

    // Rotate slower sensors (1 per cycle so RPM/Speed stay snappy)
    switch (slow_idx++ % 6) {
        case 0:
            if (parse_u8_pid(elm_cmd("0105", 400), "4105", u8)) pkt.coolant_c = (int16_t)u8 - 40;
            break;
        case 1:
            if (parse_u8_pid(elm_cmd("010F", 400), "410F", u8)) pkt.iat_c = (int16_t)u8 - 40;
            break;
        case 2:
            if (parse_maf_x10(elm_cmd("0110", 400), u16)) {
                pkt.maf_x10 = u16;
                // L/h = (MAF * 3600) / (14.7 * 720) = MAF * 0.340136
                float maf = u16 / 10.0f;
                float lh = (maf * 3600.0f) / (14.7f * 720.0f);
                if (pkt.speed_kmh > 2) {
                    pkt.l100_x10 = (uint16_t)((lh / (float)pkt.speed_kmh) * 1000.0f);
                } else {
                    pkt.l100_x10 = 0;
                }
            }
            break;
        case 3:
            if (parse_u8_pid(elm_cmd("0106", 400), "4106", u8)) {
                pkt.stft_x10 = (int16_t)((((float)u8 * 100.0f / 128.0f) - 100.0f) * 10.0f);
            }
            break;
        case 4:
            if (parse_u8_pid(elm_cmd("0107", 400), "4107", u8)) {
                pkt.ltft_x10 = (int16_t)((((float)u8 * 100.0f / 128.0f) - 100.0f) * 10.0f);
            }
            break;
        case 5:
            if (parse_batt_mv(elm_cmd("ATRV", 400), u16)) pkt.batt_mv = u16;
            break;
    }

    if (pkt.coolant_c >= 100) pkt.flags |= YF_OVERHEAT;
    else                      pkt.flags &= ~YF_OVERHEAT;
}

// ── Wi-Fi UDP Sync with Nintendo DS Lite ────────────────────────────────────

static void update_status_led() {
    bool ds_connected = (last_ds_seen_ms > 0) && (millis() - last_ds_seen_ms < 5000);
    if (elm_ready && ds_connected) {
        digitalWrite(2, HIGH); // Solid ON = everything connected!
    } else if (elm_ready) {
        digitalWrite(2, (millis() / 150) & 1); // Fast blink = ELM327 OK, waiting for DS
    } else if (ds_connected) {
        digitalWrite(2, ((millis() / 500) & 1)); // Medium blink = DS OK, waiting for ELM327
    } else {
        digitalWrite(2, (millis() % 1200) < 120); // Short pulse = AP up, idle
    }
}

static bool parse_gps_line(const char *s) {
    // Format: "GPS,<lat>,<lon>,<heading_deg>" e.g. "GPS,10.195000,-68.004000,124.5"
    // Uses strtod() instead of sscanf("%lf") because newlib-nano disables float scanf.
    if (strncmp(s, "GPS,", 4) != 0) return false;
    const char *p = s + 4;
    char *end1 = nullptr;
    double lat = strtod(p, &end1);
    if (!end1 || *end1 != ',') return false;

    char *end2 = nullptr;
    double lon = strtod(end1 + 1, &end2);
    if (!end2 || end2 == end1 + 1) return false;

    double hdg = 0.0;
    if (*end2 == ',') {
        char *end3 = nullptr;
        hdg = strtod(end2 + 1, &end3);
    }

    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
    pkt.gps_lat_e6 = (int32_t)llround(lat * 1000000.0);
    pkt.gps_lon_e6 = (int32_t)llround(lon * 1000000.0);
    while (hdg < 0.0) hdg += 360.0;
    while (hdg >= 360.0) hdg -= 360.0;
    pkt.gps_heading_x10 = (uint16_t)lround(hdg * 10.0);
    last_gps_ms = millis();
    pkt.flags |= YF_GPS_FIX;
    last_udp_ms = 0; // Push immediately to DS Lite
    return true;
}

static void handle_udp() {
    int n = udp.parsePacket();
    if (n > 0) {
        char buf[64];
        int rd = udp.read(buf, sizeof(buf) - 1);
        if (rd > 0) {
            buf[rd] = '\0';
            if (rd >= 2 && buf[0] == 'Y' && buf[1] == 'D') {
                ds_ip = udp.remoteIP();
                uint16_t rp = udp.remotePort();
                if (rp > 0) ds_port = rp;
                last_ds_seen_ms = millis();
            } else if (rd >= 4 && strncmp(buf, "GPS,", 4) == 0) {
                parse_gps_line(buf);
            }
        }
    }

    uint32_t now = millis();
    if (last_gps_ms > 0 && (now - last_gps_ms > 5000)) {
        pkt.flags &= ~YF_GPS_FIX;
    }

    if (now - last_udp_ms >= UDP_SEND_MS) {
        last_udp_ms = now;
        pkt.magic = YARIS_PACKET_MAGIC;
        pkt.version = YARIS_PACKET_VER;
        pkt.seq++;
        if (elm_ready) pkt.flags |= YF_OBD_CONNECTED;
        else           pkt.flags &= ~YF_OBD_CONNECTED;

        udp.beginPacket(ds_ip, ds_port);
        udp.write((const uint8_t *)&pkt, sizeof(pkt));
        udp.endPacket();
    }
}

static void dualboot_switch_to_centinela() {
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    if (!next) {
        Serial.println("[DUALBOOT] No se encontro la particion de Centinela");
        return;
    }
    Serial.printf("[DUALBOOT] Cambiando a Centinela (%s)...\n", next->label);
    pinMode(2, OUTPUT);
    for (int i = 0; i < 6; i++) {
        digitalWrite(2, i & 1);
        delay(80);
    }
    esp_ota_set_boot_partition(next);
    delay(100);
    ESP.restart();
}

static void dualboot_poll() {
    static uint32_t press_start = 0;
    if (digitalRead(0) == LOW) {
        if (press_start == 0) press_start = millis();
        else if (millis() - press_start >= 2000) {
            dualboot_switch_to_centinela();
        }
    } else {
        press_start = 0;
    }

    static char line[64];
    static size_t n = 0;
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r') continue;
        if (c == '\n') {
            line[n] = '\0';
            n = 0;
            if (strncmp(line, "GPS,", 4) == 0) {
                parse_gps_line(line);
            } else if (strcmp(line, "status") == 0) {
                Serial.printf("[STATUS] seq=%lu sz=%u flags=0x%02X ds=%s:%u gps_fix=%d lat=%ld lon=%ld hdg=%u\n",
                              (unsigned long)pkt.seq, (unsigned)sizeof(pkt), pkt.flags,
                              ds_ip.toString().c_str(), (unsigned)ds_port,
                              (pkt.flags & YF_GPS_FIX) ? 1 : 0,
                              (long)pkt.gps_lat_e6, (long)pkt.gps_lon_e6, (unsigned)pkt.gps_heading_x10);
            } else if (strcmp(line, "centinela") == 0 || strcmp(line, "switch") == 0) {
                dualboot_switch_to_centinela();
            } else if (strcmp(line, "log") == 0) {
                Serial.println("=== LOG ACTUAL ===");
                Serial.print(log_buf);
                Serial.println("=== LOG ANTERIOR (NVS) ===");
                Serial.print(prev_boot_log);
                Serial.println("=== FIN LOG ===");
            } else if (strcmp(line, "clearlog") == 0) {
                log_buf = "";
                prev_boot_log = "";
                if (prefs.begin("yarisds", false)) {
                    prefs.remove("log");
                    prefs.end();
                }
                Serial.println("[LOG] Borrado");
            } else if (strcmp(line, "clearmac") == 0) {
                has_saved_mac = false;
                if (prefs.begin("yarisds", false)) {
                    prefs.remove("mac");
                    prefs.end();
                }
                Serial.println("[BT] MAC guardada borrada");
            }
        } else if (n < sizeof(line) - 1) {
            line[n++] = c;
        }
    }
}

static bool is_elm_name(const String &raw_name) {
    String u = raw_name;
    u.trim();
    u.toUpperCase();
    if (u.length() == 0) return false;
    return u.indexOf("OBD") >= 0 ||
           u.indexOf("ELM") >= 0 ||
           u.indexOf("V-LINK") >= 0 ||
           u.indexOf("VLINK") >= 0 ||
           u.indexOf("VGATE") >= 0 ||
           u.indexOf("KONNWEI") >= 0;
}

static String resolve_bt_name(BTAdvertisedDevice *dev) {
    if (!dev) return "";
    String name = String(dev->getName().c_str());
    name.trim();
    if (name.length() > 0) return name;

    // Older BT 2.0 ELM327 clones often omit EIR name during inquiry; ask directly
    uint8_t *bda = *dev->getAddress().getNative();
    SerialBT.invalidateRemoteName();
    SerialBT.requestRemoteName(bda);
    char rmt[ESP_BT_GAP_MAX_BDNAME_LEN + 1];
    uint32_t t0 = millis();
    while (millis() - t0 < 500) {
        if (SerialBT.readRemoteName(rmt)) {
            String rn(rmt);
            rn.trim();
            return rn;
        }
        handle_udp();
        delay(20);
    }
    return "";
}

static bool bt_connect_elm(uint8_t addr[6], const char *label) {
    const char *pin = ELM_BT_PINS[pin_idx % 2];
    pin_idx++;
    if (pin_idx > 1) {
        SerialBT.unpairDevice(addr); // Clear stale bond before trying alternate PIN
    }
    SerialBT.setPin(pin, 4);

    char msg[20];
    snprintf(msg, sizeof(msg), "%.10s P%s", label, pin);
    set_elm_status(ELM_ST_CONNECTING, msg);

    ylog("[BT] Trying SDP connect to %s (PIN %s)...", label, pin);
    if (SerialBT.connect(addr)) {
        ylog("[BT] Connected via SDP!");
        log_save_nvs(true);
        return true;
    }

    handle_udp();
    ylog("[BT] SDP failed, trying RFCOMM ch1 NONE...");
    snprintf(msg, sizeof(msg), "CH1 NONE P%s", pin);
    set_elm_status(ELM_ST_CONNECTING, msg);
    if (SerialBT.connect(addr, 1, ESP_SPP_SEC_NONE)) {
        ylog("[BT] Connected via RFCOMM ch1 (SEC_NONE)!");
        log_save_nvs(true);
        return true;
    }

    handle_udp();
    ylog("[BT] ch1 NONE failed, trying RFCOMM ch1 AUTH...");
    snprintf(msg, sizeof(msg), "CH1 AUTH P%s", pin);
    set_elm_status(ELM_ST_CONNECTING, msg);
    if (SerialBT.connect(addr, 1, ESP_SPP_SEC_AUTHENTICATE)) {
        ylog("[BT] Connected via RFCOMM ch1 (SEC_AUTH)!");
        log_save_nvs(true);
        return true;
    }

    snprintf(msg, sizeof(msg), "FAIL PIN %s", pin);
    set_elm_status(ELM_ST_BT_FAIL, msg);
    ylog("[BT] All connect methods failed (PIN %s)", pin);
    log_save_nvs(true);
    return false;
}

void setup() {
    Serial.begin(115200);
    pinMode(0, INPUT_PULLUP);
    pinMode(2, OUTPUT);
    digitalWrite(2, LOW);
    delay(300);
    Serial.println("\n=== YarisDS ESP32 Bridge (Dual-Boot: BOOT 2s -> Centinela | Serial: log/clearlog/clearmac) ===");

    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = YARIS_PACKET_MAGIC;
    pkt.version = YARIS_PACKET_VER;
    pkt.coolant_c = 20;
    pkt.iat_c = 20;
    pkt.batt_mv = 12600;
    pkt.elm_state = ELM_ST_SCAN;
    strncpy(pkt.elm_msg, "INICIANDO...", sizeof(pkt.elm_msg) - 1);

    // Load cached ELM327 MAC + previous session log from isolated "yarisds" NVS namespace
    if (prefs.begin("yarisds", true)) {
        if (prefs.getBytesLength("mac") == 6) {
            prefs.getBytes("mac", saved_mac, 6);
            has_saved_mac = true;
        }
        prev_boot_log = prefs.getString("log", "");
        prefs.end();
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    ylog("[BOOT] YarisDS Bridge v3 started (%s | GPS + FastCAN)", running ? running->label : "?");
    if (has_saved_mac) {
        ylog("[BT] Cached MAC: %02X:%02X:%02X:%02X:%02X:%02X",
             saved_mac[0], saved_mac[1], saved_mac[2],
             saved_mac[3], saved_mac[4], saved_mac[5]);
    }

    // 1. Open Wi-Fi AP with 802.11b/g on Channel 6, power-save OFF for rock-solid DS Lite beacons
    WiFi.mode(WIFI_AP);
    WiFi.softAP(YARIS_WIFI_SSID, NULL, 6); // Open network, channel 6
    esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G);
    esp_wifi_set_ps(WIFI_PS_NONE);
    udp.begin(YARIS_UDP_PORT);
    http_srv.begin();
    ylog("[WIFI] AP '%s' at %s ch6 (UDP %d, HTTP 80)",
         YARIS_WIFI_SSID, WiFi.softAPIP().toString().c_str(), YARIS_UDP_PORT);

    // 2. Bluetooth Classic Master for ELM327 ("OBDII"), BLE disabled for better Wi-Fi coexistence
    SerialBT.onConfirmRequest([](uint32_t numVal) {
        ylog("[BT] SSP Confirm %06lu -> ACCEPT", (unsigned long)numVal);
        SerialBT.confirmReply(true);
    });
    SerialBT.begin("YarisDS-Bridge", true, true);
    SerialBT.setPin(ELM_BT_PINS[0], 4);
    ylog("[BT] Master ready (auto PIN 1234/0000 + ch1 fallback)");
}

void loop() {
    dualboot_poll();
    handle_udp();
    handle_http();
    update_status_led();
    log_save_nvs(false);

    if (!SerialBT.connected()) {
        elm_ready = false;
        elm_at_done = false;

        if (millis() - last_bt_try >= BT_RETRY_MS) {
            last_bt_try = millis();

            // Fast path: if we have a saved MAC and haven't failed twice, try direct connect first
            if (has_saved_mac && saved_mac_fails < 2) {
                if (bt_connect_elm(saved_mac, "OBD-SAVED")) {
                    saved_mac_fails = 0;
                    elm_at_done = elm_run_at_setup();
                    if (elm_at_done) {
                        elm_ready = elm_check_ecu();
                        if (elm_ready) {
                            poll_diagnostics();
                            last_diag_ms = millis();
                        }
                    }
                    last_ecu_try = millis();
                    return;
                }
                saved_mac_fails++;
            }

            // Scan BT Classic (3.84s = 3 inquiry units; enough for BT 2.0 ELM327 clones)
            set_elm_status(ELM_ST_SCAN, "ESCANEANDO...");
            SerialBT.discoverClear();
            BTScanResults *res = SerialBT.discover(3840);
            bool found_elm = false;
            uint8_t elm_addr[6] = {0};
            String found_name = "";
            int count = res ? res->getCount() : 0;
            pkt.bt_seen = (uint8_t)(count > 255 ? 255 : count);
            ylog("[BT] Scan found %d device(s)", count);

            if (res) {
                for (int i = 0; i < count; i++) {
                    BTAdvertisedDevice *dev = res->getDevice(i);
                    if (!dev) continue;
                    String name = resolve_bt_name(dev);
                    ylog("[BT]  #%d: '%s' (%s) RSSI=%d",
                         i, name.c_str(), dev->getAddress().toString().c_str(), dev->getRSSI());
                    if (is_elm_name(name)) {
                        memcpy(elm_addr, *dev->getAddress().getNative(), 6);
                        found_name = name;
                        found_elm = true;
                        break;
                    }
                }
            }

            if (found_elm) {
                if (bt_connect_elm(elm_addr, found_name.c_str())) {
                    // Cache MAC for instant reconnect next time
                    memcpy(saved_mac, elm_addr, 6);
                    has_saved_mac = true;
                    saved_mac_fails = 0;
                    if (prefs.begin("yarisds", false)) {
                        prefs.putBytes("mac", saved_mac, 6);
                        prefs.end();
                    }
                    elm_at_done = elm_run_at_setup();
                    if (elm_at_done) {
                        elm_ready = elm_check_ecu();
                        if (elm_ready) {
                            poll_diagnostics();
                            last_diag_ms = millis();
                        }
                    }
                    last_ecu_try = millis();
                }
            } else {
                char msg[20];
                snprintf(msg, sizeof(msg), "NO OBD (%d BT)", count);
                set_elm_status(ELM_ST_SCAN, msg);
                log_save_nvs(true);
            }
        }
        delay(20);
        return;
    }

    // BT is connected: make sure AT setup ran once, then poll ECU until ready
    if (!elm_at_done) {
        elm_at_done = elm_run_at_setup();
        if (!elm_at_done) {
            set_elm_status(ELM_ST_NO_ECU, "ELM NO RESP ATZ");
            ylog("[ELM] AT setup returned no response");
            log_save_nvs(true);
            wait_with_udp(2000);
            return;
        }
        last_ecu_try = 0;
    }

    if (!elm_ready) {
        if (millis() - last_ecu_try >= 2500) {
            last_ecu_try = millis();
            elm_ready = elm_check_ecu();
            if (elm_ready) {
                poll_diagnostics();
                last_diag_ms = millis();
            }
        }
        delay(20);
        return;
    }

    poll_fast_pids();

    if (millis() - last_diag_ms >= DIAG_INTERVAL_MS) {
        last_diag_ms = millis();
        poll_diagnostics();
    }
}
