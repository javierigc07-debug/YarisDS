#pragma once
#include <stdint.h>

// Shared UDP telemetry packet between ESP32 (BT ELM327 bridge) and Nintendo DS Lite.
// Packed little-endian binary struct (~68 bytes) for minimal latency over 802.11b Wi-Fi.

#define YARIS_WIFI_SSID      "YarisDS"
#define YARIS_ESP32_IP       "192.168.4.1"
#define YARIS_UDP_PORT       4210
#define YARIS_PACKET_MAGIC   0x5944  // 'YD'
#define YARIS_PACKET_VER     3

// Flags bitmask
#define YF_OBD_CONNECTED     (1u << 0)  // ESP32 is connected to ELM327 + ECU
#define YF_DEMO_MODE         (1u << 1)  // ESP32 is sending simulated data
#define YF_OVERHEAT          (1u << 2)  // coolant_c >= 100
#define YF_IDLE_UNSTABLE     (1u << 3)  // idle RPM variation > 200
#define YF_GPS_FIX           (1u << 4)  // Valid GPS fix received (Android radio / UART)

// Detailed ELM327 / BT connection stage (reported in SETUP screen)
#define ELM_ST_SCAN          0  // Scanning BT Classic for OBDII/ELM
#define ELM_ST_CONNECTING    1  // Found device, opening RFCOMM SPP
#define ELM_ST_BT_FAIL       2  // RFCOMM connect failed (retrying PIN/ch1)
#define ELM_ST_INIT          3  // BT connected, running ATZ/ATSP0 init
#define ELM_ST_NO_ECU        4  // ELM327 responded, waiting for Yaris ECU
#define ELM_ST_OK            5  // ELM327 + ECU live telemetry OK

// Cylinder status values (2 bits or 1 byte each)
#define CYL_UNKNOWN          0
#define CYL_OK               1
#define CYL_WARN             2
#define CYL_FAULT            3

#define YARIS_MAX_DTCS       6

typedef struct __attribute__((packed)) {
    uint16_t magic;          // YARIS_PACKET_MAGIC
    uint8_t  version;        // YARIS_PACKET_VER
    uint8_t  flags;          // YF_* bitmask
    uint32_t seq;            // Monotonic packet counter

    // Live engine telemetry (scaled integers = fast, zero float ABI issues)
    uint16_t rpm;            // 0..8500 RPM
    uint8_t  speed_kmh;      // 0..255 km/h
    int16_t  coolant_c;      // -40..215 C
    int16_t  iat_c;          // -40..215 C
    uint8_t  throttle_pct;   // 0..100 %
    uint8_t  engine_load;    // 0..100 %
    uint16_t maf_x10;        // MAF g/s * 10 (e.g. 42 = 4.2 g/s)
    int16_t  stft_x10;       // Short Term Fuel Trim % * 10 (e.g. +15 = +1.5%)
    int16_t  ltft_x10;       // Long Term Fuel Trim % * 10
    uint16_t batt_mv;        // Battery voltage in mV (e.g. 13800 = 13.8V)
    uint16_t l100_x10;       // Consumption L/100km * 10 (e.g. 64 = 6.4)

    // Cylinders 1..4 (Mode 06 misfires + status)
    uint16_t misfire[4];     // Misfire count per cylinder (0..65535)
    uint8_t  cyl_status[4];  // CYL_UNKNOWN / OK / WARN / FAULT

    // Diagnostic Trouble Codes (active + pending, ASCII 5 chars each, e.g. "P0301")
    uint8_t  dtc_count;      // 0..YARIS_MAX_DTCS
    uint8_t  dtc_pending;    // Bitmask: bit i = 1 if dtc[i] is pending (Mode 07)
    char     dtcs[YARIS_MAX_DTCS][6]; // Null-terminated "P0301\0"

    // Live BT/ELM327 diagnostics shown on DS Lite SETUP screen
    uint8_t  elm_state;      // ELM_ST_*
    uint8_t  bt_seen;        // Number of BT devices seen in last scan
    char     elm_msg[20];    // Short null-terminated detail (device name / reply)

    // Live GPS telemetry (from Android head unit USB-Serial or UDP)
    int32_t  gps_lat_e6;     // Latitude * 1,000,000 (e.g. 10190000 = 10.190000)
    int32_t  gps_lon_e6;     // Longitude * 1,000,000 (e.g. -68000000 = -68.000000)
    uint16_t gps_heading_x10;// Heading in degrees * 10 (0..3599, 0=North, 900=East)
} YarisPacket;
