<p align="center">
  <img src="docs/media/hygrow-iot-banner.jpg" width="100%" alt="Illustration of an ESP32-S3 board and a probe in a hydroponic reservoir">
</p>

<h1 align="center">HyGrow IoT</h1>
<p align="center"><strong>ESP32-S3 sensor firmware with onboard diagnostics and offline telemetry.</strong></p>

<p align="center">
  <a href="https://github.com/Vaibhavsh0120/HyGrow_IoT/releases/latest">Latest stable firmware</a> ·
  <a href="VERSION">Source version</a> ·
  <a href="https://github.com/Vaibhavsh0120/HyGrow_IoT/actions/workflows/verify.yml"><img src="https://github.com/Vaibhavsh0120/HyGrow_IoT/actions/workflows/verify.yml/badge.svg?branch=main" alt="Firmware verification"></a>
  <a href="docs/BOARD_SETUP.md#what-you-need"><img src="https://img.shields.io/badge/board-ESP32--S3%20N16R8-292929" alt="ESP32-S3 N16R8 board"></a>
</p>

<p align="center">
  <a href="#first-setup">Wire and flash</a> ·
  <a href="docs/ESP32-S3%20Sensor%20Wiring%20Diagram.png">Wiring diagram</a> ·
  <a href="docs/WEB_DOCTOR.md">Web Doctor</a> ·
  <a href="docs/APP_LOCAL_TELEMETRY_HANDOFF.md">Telemetry integration</a>
</p>

HyGrow IoT runs on an **ESP32-S3 N16R8**. It measures air temperature and humidity, light, water temperature, reservoir level, TDS, and pH, and calculates VPD. **Web Doctor** shows live readings, calibration, and diagnostics from a browser on the same network.

## System architecture

```mermaid
flowchart TD
    Sensors["Grow-system sensors"] --> Sample["ESP32-S3 sensor sample"]
    Sample --> Local["Web Doctor and Direct LAN readings"]
    Sample --> Worker["Paired cloud upload worker"]
    Worker <-->|Buffer and replay| Queue["LittleFS telemetry queue"]
    Worker -->|Signed HTTPS| Cloud["HyGrow API"]
```

Local readings work over reachable Wi-Fi during an internet outage. Paired boards buffer measured samples in LittleFS and upload them when the connection returns. NVS stores pairing, settings, and calibration.

### Telemetry layout

The dashboard, LAN status, and cloud uploads share the same completed sensor sample. It includes timing, values, and per-sensor health. [Sample fields and cloud receipt data](docs/APP_LOCAL_TELEMETRY_HANDOFF.md#telemetry-layout)

## First setup

1. Connect the probes using the wiring diagram, or start with the board alone and use Demo Mode.
2. Follow the board setup guide to configure and flash the firmware. Initialize LittleFS on a new board.
3. Pair in HyGrow over Bluetooth, then open Web Doctor from a browser on the same Wi-Fi network.

[Wiring diagram](docs/ESP32-S3%20Sensor%20Wiring%20Diagram.png) · [Full board setup](docs/BOARD_SETUP.md)

## Documentation

[Contributing](CONTRIBUTING.md) · [Code of conduct](CODE_OF_CONDUCT.md) · [Report a vulnerability](SECURITY.md) · [Reuse requires written permission](LICENSE)

| Guide | Covers |
| --- | --- |
| [Board setup](docs/BOARD_SETUP.md) | Pin assignments, first flash, enrollment, and pairing |
| [Web Doctor](docs/WEB_DOCTOR.md) | Sensor settings, calibration, device recovery, and LED signals |
| [Firmware maintenance](docs/FIRMWARE.md) · [Contributor guide](AGENTS.md) | Build tools, checks, release tags, wireless updates, and rollback |
| [App and telemetry integration](docs/APP_LOCAL_TELEMETRY_HANDOFF.md) | Discovery, encrypted LAN reads, signed cloud uploads, and the sample schema |
| Historical evidence | [3.1.4 audit](docs/IOT_AUDIT_V3.1.4.md) · [October 2026 security review](docs/SECURITY_REVIEW_2026-10-31.md) · [Bench verification](docs/HARDWARE_VERIFICATION_2026_10_31.json) |

---

### 🌱 Growing or building with HyGrow? [Give this repository a star ⭐](https://github.com/Vaibhavsh0120/HyGrow_IoT) to help more growers and makers find it.
