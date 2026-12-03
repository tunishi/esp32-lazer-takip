# Laser Target-Tracking Turret — Standalone ESP32 Variant

Two-axis laser turret that runs entirely on an ESP32: no camera, no PC. An HC-SR04 ultrasonic
sensor mounted in line with the laser sweeps the pan axis; when something comes inside the lock
distance, the turret stops, locks on and fires the laser, then resumes scanning when the target
moves away.

Tested on hardware: the ESP32 + HC-SR04 scan-and-lock loop runs on the pan-tilt mount without a PC.

<!-- TODO: photo of the turret -->
<!-- TODO: GIF of the radar dashboard during a scan -->

> The PC/camera-driven variant lives in [esp32-lazer-takip-kamera](https://github.com/tunishi/esp32-lazer-takip-kamera).

## How it works

- **Scan / lock state machine** — the pan servo sweeps 0–180° in 2° steps while the sensor is
  pinged every 60 ms. A reading under the lock distance switches to `LOCKED` (scan stops,
  laser on); the lock is released only once the reading exceeds the lock distance + 20 cm, so the
  hysteresis band keeps it from chattering at the threshold. Tilt is held at a fixed angle.
- **Runtime-tunable lock distance** — default 100 cm, adjustable between 10 and 200 cm from the
  dashboard. Out-of-range values are rejected, and the value is stored in NVS (`Preferences`),
  so it survives a reboot.
- **Radar dashboard** — the ESP32 joins the local WiFi network and serves a canvas-based radar
  page (`WebServer`, port 80, mDNS name `esp32-turret.local`) with a live sweep, the angle /
  distance / lock-state readout, a distance history sparkline with the lock threshold drawn on it,
  and a settings panel for the lock distance.
- **Power** — WiFi TX power is lowered to 11 dBm and the servos are attached only after WiFi is
  up, to reduce current spikes on the shared supply.
- **Android app** (`android-app/`) — a WebView wrapper that opens the dashboard at a
  user-entered IP address and remembers it.

### HTTP endpoints

| Route | Method | Returns / does |
|---|---|---|
| `/` | GET | Radar dashboard (HTML, embedded in the firmware) |
| `/status` | GET | `angle`, `dist`, `locked`, `maxRange`, `lockDistance` (JSON) |
| `/config` | GET | Current lock distance (JSON) |
| `/config` | POST | `lockDistance=<cm>`: sets and persists the lock distance |
| `/info` | GET | IP address, mDNS name, WiFi RSSI (JSON) |

## Hardware

| Part | ESP32 pin |
|---|---|
| Pan servo (SG90) signal | GPIO14 |
| Tilt servo (SG90) signal | GPIO27 |
| Laser module (KY-008) `S` | GPIO26 |
| HC-SR04 `TRIG` | GPIO25 |
| HC-SR04 `ECHO` | GPIO34 — **through a 1 kΩ / 2 kΩ divider** (5 V → ~3.3 V) |

Servos, laser and sensor run from a separate 4×AA pack with a common ground to the ESP32.
Powering the servos from the ESP32's own 5 V / 3V3 pin causes brownout resets.

## Build & flash

Requires [PlatformIO](https://platformio.org/) (VS Code extension or CLI).

```bash
cp include/wifi_secrets.h.example include/wifi_secrets.h   # fill in SSID / password
pio run -t upload
pio device monitor        # 115200 baud, prints the assigned IP
```

`wifi_secrets.h` is git-ignored. Then open `http://esp32-turret.local` (or the printed IP) from
a device on the same network.

**Android app:** open `android-app/` in Android Studio and run it on a phone on the same network.

## Stack

`C++` · `ESP32 (Arduino framework)` · `PlatformIO` · `ESP32Servo` · `Preferences (NVS)` · `HTML/JS canvas` · `Android (Java, WebView)`
