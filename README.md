# YarisDS

Dashboard de telemetría OBD-II en tiempo real y minimapa GPS para **Toyota Yaris**, corriendo nativamente en una **Nintendo DS Lite** mediante un puente **ESP32** (Bluetooth ELM327 + Wi-Fi 802.11b UDP) y una app compañera de **Android** para puente GPS desde el radio del vehículo.

## Capturas

| Minimapa GPS (estilo NFS) | Tacómetro + Shift Light |
| :---: | :---: |
| ![Minimapa GPS](docs/screenshots/dashboard_minimap.png) | ![Tacómetro y Shift Light](docs/screenshots/dashboard_telemetry.png) |
| **Sensores OBD-II en vivo** | **Diagnóstico de cilindros (Mode 06)** |
| ![Sensores en vivo](docs/screenshots/dashboard_sensors.png) | ![Diagnóstico de cilindros](docs/screenshots/dashboard_cylinders.png) |

## Arquitectura

```
[ECU Toyota Yaris] ──(OBD-II)──▶ [ELM327 BT] ──(BT Classic SPP)──▶ [ESP32] ──(Wi-Fi AP 802.11b / UDP 20 Hz)──▶ [Nintendo DS Lite]
                                                                      ▲
                                                  [Android Head Unit] ┘ (GPS vía USB-Serial / UDP)
```

## Estructura del proyecto

- `nds/` — Firmware homebrew para Nintendo DS Lite (C + libnds / dswifi9 / Calico WFC). Incluye interfaz dual-screen, sprite del Yaris, diagnóstico de cilindros/DTCs y minimapa offline (`valencia_map.h`), además del binario listo para flashcart (`YarisDS.nds`).
- `esp32/` — Firmware PlatformIO (Arduino) para ESP32. Crea el AP Wi-Fi `YarisDS` (`192.168.4.1`, UDP puerto `4210`), se conecta al adaptador Bluetooth ELM327, lee PIDs en vivo, misfires (Mode 06) y DTCs (Mode 03/07), y reenvía paquetes empaquetados a 20 Hz junto con los datos GPS.
- `android/` — App ligera (`YarisGPS.apk`) que lee el GPS del radio Android y lo envía al ESP32 por USB-Serial.
- `shared/` — Definición compartida del protocolo binario UDP (`yaris_packet.h`).
- `tools/` — Scripts en Python para generar el mapa vectorizado desde OpenStreetMap (`build_valencia_map.py`), compilar/firmar el APK (`build_android_apk.py`) y simular conducción (`test_valencia_drive.py`).
- `preview.html` — Vista previa interactiva del dashboard y minimapa en el navegador.

## Compilación rápida

### Nintendo DS (`nds/`)
Requiere **devkitPro** (`devkitARM`, `libnds`, `dswifi`):
```bash
cd nds
make
```
Genera `nds/YarisDS.nds`.

### ESP32 (`esp32/`)
Requiere **PlatformIO**:
```bash
cd esp32
pio run -t upload
```

### Android (`android/`)
Requiere Android SDK + Java (ver rutas configurables en `tools/build_android_apk.py`):
```bash
python tools/build_android_apk.py
```
Genera `android/YarisGPS.apk`.

### Mapa offline (`tools/`)
```bash
python tools/build_valencia_map.py
```
Descarga/procesa tiles de OpenStreetMap y regenera `nds/source/valencia_map.h`.
