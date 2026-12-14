# MR60FDA2 60GHz Radar & BH1750 Sensor-Hub Firmware (XIAO ESP32-C6)

Custom **ESP-IDF v5.5** firmware for the **Seeed Studio MR60FDA2 60GHz mmWave Fall Detection Sensor Kit** (`XIAO ESP32-C6`), engineered specifically for **AIrekaEdgeSensorHub** (`Fda2UsbSerialReader.kt`).

## Hardware Pin Mapping (MR60FDA2 Kit)

| Peripheral | XIAO ESP32-C6 Pins | Details |
| :--- | :--- | :--- |
| **MR60FDA2 60GHz Radar** | `TX = GPIO16`, `RX = GPIO17` | `UART1` @ `115200 8N1` (Seeed TinyFrame `0x01`: `0x0F09` presence, `0x0E02` fall, `0x0E06` params) |
| **BH1750 Lux Sensor** | `SDA = GPIO22`, `SCL = GPIO23` | `I2C0` @ `100 kHz`, address `0x23` (`0x5C` fallback), continuous 1 lx high-res mode |
| **WS2812 RGB Status LED** | `GPIO1` | RMT GRB: **Flashing Red** = Fall, **Emerald Cyan** = Presence, **Dim Blue** = Clear |
| **XIAO User LED** | `GPIO15` | Active-LOW yellow status indicator |
| **RF Antenna Switch** | `GPIO3` (`EN=0`), `GPIO14` (`SEL`) | Enables FM8625H RF switch (`0` = ceramic antenna, `1` = external U.FL) |
| **USB-OTG CDC-ACM** | Native `USB_SERIAL_JTAG` | `VID 0x303A` (`12346`), `PID 0x1001` (`4097`) matching `res/xml/device_filter.xml` |

## Dual Sensor-Hub Outputs

1. **USB-OTG Binary Stream (`115200 bps` CDC-ACM):**
   Streams atomic `0x53 0x59 ... 0x54 0x43` packets at `5 Hz` and immediately on radar state edges:
   - `ctrl=0x80, cmd=0x01` (1 byte): `human_presence` (`0x00` / `0x01`)
   - `ctrl=0x83, cmd=0x01` (1 byte): `fall_detected` (`0x00` / `0x01`)
   - `ctrl=0x84, cmd=0x01` (2 bytes BE16): `ambient_lux` (`0..65535` lx from BH1750)
   - Also accepts newline commands from USB host: `PARAMS`, `RESET`, `HEIGHT=0..6`, `THRESH=0..6`, `SENS=0..2`.

2. **Wi-Fi WebSocket & Web Dashboard (`AIreka-MR60FDA2` SoftAP @ `192.168.4.1` + NVS Station):**
   - **WebSocket (`ws://192.168.4.1/ws` or `ws://<sta-ip>/ws`):** Pushes JSON frames matching `Fda2UsbSerialReader.connectWebSocket()`:
     ```json
     {"human_presence":true,"fall_detected":false,"ambient_lux":142.5,"bh1750_online":true,"install_height_m":2.70,"height_threshold_m":0.20,"sensitivity":15,"radar_rx_frames":120,"radar_crc_errors":0}
     ```
   - **Web UI (`http://192.168.4.1/`):** Live WebSocket monitor, radar mounting height (`2.4–3.0 m`), fall threshold (`0.0–0.6 m`), sensitivity (`Low/Med/High`), and Wi-Fi router setup (`/api/wifi?ssid=...&pass=...`).

## Flashing from Android Termux (USB-OTG)

Plug the MR60FDA2 USB-C port into your phone and run from the repo root:
```bash
./flash_mr60fda2.sh
```
