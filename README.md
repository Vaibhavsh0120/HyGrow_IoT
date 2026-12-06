<p align="center">
  <img src="docs/media/hygrow-iot-banner.jpg" width="100%" alt="Illustration of an ESP32-S3 board and a probe in a hydroponic reservoir">
</p>

<h1 align="center">HyGrow IoT</h1>
<p align="center"><strong>ESP32-S3 sensor firmware with onboard diagnostics and offline telemetry.</strong></p>

<p align="center">
  <a href="https://github.com/Vaibhavsh0120/HyGrow_IoT/releases/latest">Latest stable firmware</a> ·
  <a href="VERSION">Source version</a> ·
  <a href="https://github.com/Vaibhavsh0120/HyGrow_IoT/actions/workflows/verify.yml"><img src="https://github.com/Vaibhavsh0120/HyGrow_IoT/actions/workflows/verify.yml/badge.svg?branch=main" alt="Firmware verification"></a>
  <a href="#what-you-need"><img src="https://img.shields.io/badge/board-ESP32--S3%20N16R8-292929" alt="ESP32-S3 N16R8 board"></a>
</p>

<p align="center">
  <a href="#first-setup">Wire and flash</a> ·
  <a href="docs/ESP32-S3%20Sensor%20Wiring%20Diagram.png">Wiring diagram</a> ·
  <a href="#using-the-dashboard">Web Doctor</a> ·
  <a href="docs/APP_LOCAL_TELEMETRY_HANDOFF.md">Telemetry integration</a>
</p>

This repository contains the [HyGrow](https://github.com/Vaibhavsh0120/HyGrow) firmware and Web Doctor, the dashboard served by the board on your local network.

## Documentation

| Need | Start here |
| --- | --- |
| Wire, provision, and use a board | [Wiring diagram](docs/ESP32-S3%20Sensor%20Wiring%20Diagram.png), [first setup](#first-setup), [wireless updates](#wireless-firmware-updates), [Web Doctor](#using-the-dashboard), and [recovery](#recovery-and-troubleshooting) |
| Integrate the board with an app or backend | [Local discovery and telemetry contract](docs/APP_LOCAL_TELEMETRY_HANDOFF.md) |
| Maintain and release firmware | [Contributor guide](AGENTS.md), [version and checks](#firmware-version-and-checks), [source version](VERSION), and [published firmware](https://github.com/Vaibhavsh0120/HyGrow_IoT/releases/latest) |
| Review historical evidence | [3.1.4 code audit](docs/IOT_AUDIT_V3.1.4.md), [October 2026 security review](docs/SECURITY_REVIEW_2026-10-31.md), and [October 2026 hardware verification record](docs/HARDWARE_VERIFICATION_2026_10_31.json). These records describe the older firmware and Firebase configuration. |

## Capabilities

| Feature | What it does |
| --- | --- |
| **Sensor monitoring** | Reads air temperature, humidity, light, water temperature, reservoir level, TDS, and pH. It calculates VPD from air temperature and humidity. |
| **Web Doctor** | Shows live readings and device logs, guides calibration, and lets you change enabled sensors, pins, and sampling intervals. Demo Mode supplies labelled simulated readings. |
| **Bluetooth setup** | Pairs an enrolled board and restores Wi-Fi from the mobile app or a supported desktop browser. |
| **Local readings** | Serves Web Doctor and LAN telemetry over Wi-Fi, including when the router has no internet. |
| **Cloud upload** | Sends signed readings from a paired board and buffers measured samples in LittleFS during outages. |

## System architecture

```mermaid
flowchart LR
    Sensors["Six grow-system sensors"] --> Board["ESP32-S3"]
    Board <-->|"Readings and settings over Wi-Fi"| Doctor["Web Doctor in browser"]
    Board <-->|"Bluetooth setup and encrypted LAN status"| App["HyGrow app and supported browsers"]
    Board <-->|"UDP discovery and read-only HTTP when unenrolled"| Local["LAN client"]
    Board -->|"Paired readings"| Worker["Cloud worker"]
    Worker <-->|"Buffer and replay"| Queue[("LittleFS telemetry queue")]
    Worker -->|"Signed HTTPS telemetry"| API["HyGrow API"]
```

The sensor and network tasks run on separate FreeRTOS cores. Local HTTP,
Web Doctor WebSocket updates, and cloud uploads share one completed sensor
sample. The board stores settings, calibration, and pairing in NVS, and
serves Web Doctor from assets bundled with the firmware.

| Board state | LAN access | Internet access |
| --- | --- | --- |
| **Unenrolled** | UDP discovery on port **39400** and read-only JSON at `http://<device-ip>/status` | Keeps readings local |
| **Enrolled and paired** | Bonjour or paired hostname discovery and encrypted Direct readings | Uploads signed telemetry to the HyGrow API when online |

The integration handoff documents discovery messages, fields, and mobile permissions. [Local discovery and sensor status](docs/APP_LOCAL_TELEMETRY_HANDOFF.md)

### Startup and ownership

On startup the board restores its saved configuration and derives its device
ID from the factory eFuse MAC. An unenrolled board with saved Wi-Fi settings
offers read-only LAN status. An enrolled board resumes a saved owner or
pending claim, or opens Bluetooth setup for a new claim. First pairing
requires internet so the HyGrow API can confirm ownership.

A firmware-only USB upload preserves the device ID and saved pairing.
[Recovery and troubleshooting](#recovery-and-troubleshooting)

## What you need

- An **ESP32-S3 N16R8** board (16 MB flash, 8 MB PSRAM).
- The sensors you plan to use. You can start with **Demo Mode** before wiring
  them.
- [PlatformIO](https://platformio.org/) (recommended), or an Arduino IDE
  with the ESP32-S3 board package and the libraries listed in
  [`platformio.ini`](platformio.ini).
- Python 3 for the Web Doctor asset tools and firmware checks.

## Default wiring

Match these defaults on the board and use the [ESP32-S3 sensor wiring diagram](docs/ESP32-S3%20Sensor%20Wiring%20Diagram.png) when connecting each probe.

| Sensor and example purchase link | Protocol | Default ESP32-S3 pins | Jumper cable colors | Note |
| --- | --- | --- | --- | --- |
| [Water level sensor](https://amzn.in/d/0cKf4nuQ) | Analog | GPIO1 S / analog output, GPIO5 power control | White signal, orange power control | Power is switched on briefly to reduce corrosion. Firmware checks for an open input after each reading. Calibrate the installed probe before using the percentage. |
| [BH1750 light sensor](https://amzn.in/d/09NZHxCq) | I2C | GPIO8 SDA, GPIO9 SCL | Purple SDA, grey SCL | Ambient light sensor. |
| [DFRobot Gravity analog TDS](https://robocraze.com/products/dfrobot-gravity-analog-tds-water-quality-sensor-meter-for-arduino) | Analog | GPIO2 A / analog output | Yellow | Readings are median-filtered. An open ADC input produces `null` until the probe reconnects. |
| [Hexonix DHT22 AM2302](https://amzn.in/d/07a1dbpF) | Digital | GPIO6 DATA | Green | Air temperature and humidity. |
| [DFRobot Gravity Lab pH V2](https://robu.in/product/dfrobot-gravity-lab-grade-analog-ph-sensor-meter-kit-v2/) | Analog | GPIO7 signal | — | Starts disabled until enabled and calibrated; supports 3.3 V. |
| [amiciSense DS18B20 kit](https://amzn.in/d/0exQsfGD) | OneWire | GPIO4 DATA / DQ | Blue | Waterproof water-temperature probe. |
| Built-in RGB LED | NeoPixel | GPIO48 (reserved) | — | Onboard WS2812 status light. |

Use **red** cables from **3V3** to sensor **VCC** (except switched water-level
power), and **black** cables from **GND** to every sensor's **GND**. These
colors are the project's jumper-cable convention; follow terminal labels
when connecting a sensor's existing leads.

Water-level VCC comes from the switched 3.3 V supply controlled by GPIO5.
GPIO5 is HIGH during a reading and LOW otherwise. Use an active-high 3.3 V
load switch to supply the sensor unless its current draw has been confirmed
safe for direct GPIO powering.

These GPIO values are the firmware defaults for first boot, factory reset,
and each sensor's **Reset** action. Previously saved pin settings override
the defaults. You can change sensor pins and enabled states in
**Settings → Sensor hardware** after connecting to the device. Select **Save hardware settings** and restart to apply the changes. The pH sensor starts disabled.

<details>
<summary>Which pins cannot be used for sensors?</summary>

The dashboard and firmware reject these pins on this ESP32-S3 N16R8 board:

| Pins | Why they are not allowed |
| --- | --- |
| GPIO0, GPIO3, GPIO45, GPIO46 | Boot pins. A sensor connected here could change how the board starts. |
| GPIO19, GPIO20 | USB data pins. Using them can break the board's USB connection. |
| GPIO22–37 | Not available for sensor wiring on this board; some are used by flash or PSRAM. |
| GPIO48 | Reserved for the onboard RGB status LED. |
| GPIO49 and above | Not valid sensor GPIOs on this board. |

TDS, pH, and the water-level signal also need an **ADC1 pin (GPIO1–10)**
because they are analog inputs. GPIO3 is still forbidden even though it falls
in that range. Each assigned sensor pin must be unique. See the
[ESP32-S3 DevKitC-1 board guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.0.html)
and [hardware pin guidance](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32s3/schematic-checklist.html)
for the board details.

</details>

## First setup

Follow these steps for an enrolled board. Wire the probes using the [default GPIO assignments](#default-wiring), or use Demo Mode to try Web Doctor with the board alone.

1. Copy [`example.secrets.h`](example.secrets.h) to `secrets.h` in the project
   root. Set the board's unique bootstrap key and the HTTPS API origin. The
   board uses its stable `esp32-<eFuse MAC>` hardware ID as its Device ID.
   Use this ID for both identifiers when enrolling the board in the backend. Keep
   real `secrets.h` files and enrolled firmware binaries private. An empty
   admin password uses the default pairing password on an enrolled board.
   [Backend enrollment guide](https://github.com/Keys-3/HyGrow_Software/blob/main/Backend/README.md#device-pairing-and-crop-history)
2. Build the firmware with PlatformIO:

   ```powershell
   pio run -e esp32-s3-n16r8
   ```

3. On a new board, initialize LittleFS for the telemetry queue:

   ```powershell
   pio run -e esp32-s3-n16r8 -t uploadfs
   ```

4. Upload the firmware:

   ```powershell
   pio run -e esp32-s3-n16r8 -t upload
   ```

5. In HyGrow, sign in and open **Settings → Manage devices → Add device** in the mobile app or a browser with Bluetooth support.
   Select the board and look for it to blink. Choose a 2.4 GHz Wi-Fi network,
   then enter the Wi-Fi and device access passwords. Fresh and ownership-reset
   boards wait for these details over Bluetooth. First setup
   requires internet to confirm the owner and issue the board's access token.
   [Android and iOS releases](https://github.com/Keys-3/HyGrow_Software/releases/latest)
6. From a browser on the joined network, open `http://HyGrow-XXXX.local/` or
   the address printed on the serial console.

PlatformIO bundles the matching Web Doctor into every firmware build. For a
routine upgrade, run the firmware upload command in step 4. This preserves
saved settings and pairing in NVS and the telemetry queue in LittleFS.

### Wireless firmware updates

Boards running 3.2.6 or earlier need one firmware-only USB upgrade to 3.2.7
or later using their existing enrollment credentials. This saves the board's
factory enrollment to NVS so the public firmware image can boot with the
same identity. Keep the existing NVS, LittleFS, and two-slot partition layout.
New boards can receive this firmware when they are provisioned.

During USB provisioning, build with PlatformIO, read the installed bootloader
from ESP32-S3 flash at `0x0` for `0x8000` bytes, then run
`python tools/provision-ota-bootloader.py <readback-file>`. Copy the two printed
fields into the private `secrets.h` and rebuild the personalized application.
Install it into the board's verified running app slot. Preserve the bootloader,
partition table, OTA metadata, NVS and LittleFS during that application upload.
The ESP32 compares the installed bootloader to the provisioned fingerprint at
each boot. An unverified bootloader leaves wireless updates unavailable.

The first owner can use **Manage devices → Firmware update** in HyGrow.
The board downloads through HyGrow Cloud while it has internet access. The
browser or phone can be on a different network. Keep the board powered while
it downloads and restarts.

Starting with firmware 3.2.9, the onboard status LED blinks cyan while downloading,
turns white while verifying the image, and blinks blue twice while the new firmware
starts and checks in. It briefly turns green after a successful update or blinks
red after a failed update or rollback, then resumes its normal status indication.
When upgrading from an older build, the new LED patterns begin after the restart.

The firmware checks the board-specific authorization, the release size and SHA-256
digest, and the ESP32 image before selecting the inactive app slot for startup.
If the transfer is interrupted, the board keeps booting its current firmware.
The new firmware has three minutes to boot and upload a current sensor report.
If it fails that check or reboots before confirming, the bootloader falls back
to the last working app slot. The update writes the app slot and OTA metadata.
The existing pairing, calibration, and LittleFS telemetry stay in place.

From firmware 3.2.10, the first owner can restore a compatible published release
through HyGrow. The selected release must be 3.2.8 or later and older than the
installed firmware. The restored firmware must pass the same startup check. If
it fails to start and check in, the bootloader returns to the version that was
running before the restore.

A `firmware-v<version>` tag on `main` publishes a stable release. Set the tag to
the value in [`VERSION`](VERSION). The workflow builds
`hygrow-esp32-s3-n16r8.bin` with the public example configuration. Validate the
release on a lab board before wider rollout, including recovery from a power
loss during download or trial boot.

### Calibrate the water level

The app and Web Doctor show a water-level percentage after the real probe has
been calibrated. Use its final mounted position
and the nutrient solution you normally run. Exposed-trace probes measure
the wetted part of their sensing strip, so position it across the water-depth
range you want to monitor. The displayed value estimates depth over the
calibrated range.

1. In Web Doctor, open **Live Calibration → Water level**. In **Manage devices**, choose
   **Calibrate sensor → Water level**. The web app opens Web Doctor in a new tab.
   The mobile app opens it in the app.
2. With the tank empty and the sensing strip dry, select **Capture empty**.
3. Fill the tank to its normal full mark, wait for the water to settle, and
   select **Capture full and save**.
4. Check the water-level reading at the full mark and at a known lower level.

The USB serial commands `wl empty`, `wl full` and `wl status` remain
available at 115200 baud for calibration and diagnostics.

If the full reading is less than 100 mV above the empty reading, check the probe position,
switched 3.3 V supply, common ground and signal wire, then repeat the captures.
The calibration survives reboot. Calibrate again if the probe or its mount changes.

### PlatformIO troubleshooting

The project pins Espressif32 7.1.3 and the library versions below.

On Windows, the build selects the ESP32-S3 assembler and linker directly
from PlatformIO's Espressif package. This prevents
`as: unrecognized option '--longcalls'` when toolchain aliases are missing
and a host assembler such as MSYS2's `as.exe` is on `PATH`.
Reinstall the toolchain if PlatformIO reports missing ESP32-S3 binutils.

```powershell
pio pkg install --global --tool "espressif/toolchain-xtensa-esp32s3@8.4.0+2021r2-patch5" --force
pio run -e esp32-s3-n16r8
```

If a build reports `sdkconfig.h: No such file or directory` and VS Code also
reports missing ESP32 SDK folders, reinstall the incomplete framework package,
then regenerate IntelliSense:

```powershell
pio pkg install -g -t "platformio/framework-arduinoespressif32@~4.20017.0" --force
pio project init --ide vscode -e esp32-s3-n16r8
pio run -e esp32-s3-n16r8
```

If VS Code repeatedly installs PlatformIO when opening the project, first
check that your existing `platformio --version` works. In local workspace
settings, turn off `platformio-ide.useBuiltinPIOCore` and set
`platformio-ide.customPATH` to the directory containing that working CLI.
Keep this machine-specific path in the ignored `.vscode/settings.json`.
Reload the VS Code window after changing those settings.

### Using Arduino IDE

Select **ESP32S3 Dev Module** with these board settings:

| Setting | Value |
| --- | --- |
| USB CDC on boot | Enabled |
| CPU frequency | 240 MHz |
| Flash mode | QIO 80 MHz |
| Flash size | 16 MB |
| Partition scheme | 16 MB flash, 3 MB app, about 9.9 MB filesystem |
| PSRAM | OPI PSRAM |
| Upload mode | UART0 / Hardware CDC |

Install the dependencies from [`platformio.ini`](platformio.ini). Before
compiling or uploading the sketch, generate the firmware's asset header from
the project root:

```powershell
python tools/build-web-assets.py --embed src/core/web_doctor_assets.generated.h
```

Use a LittleFS upload plugin to initialize the filesystem on a new board.

For Arduino IDE or CLI, install these libraries. PlatformIO installs them
from `platformio.ini` automatically.

| Library | Author | Version |
| --- | --- | --- |
| ESPAsyncWebServer | ESP32Async | 3.12.1 |
| AsyncTCP | ESP32Async | 3.5.0 |
| ArduinoJson | Benoit Blanchon | 7.4.3 |
| Adafruit NeoPixel | Adafruit | 1.15.5 |
| Adafruit Unified Sensor | Adafruit | 1.1.15 |
| DHT sensor library | Adafruit | 1.4.7 |
| DallasTemperature | Miles Burton | 4.0.6 |
| OneWire | Paul Stoffregen | 2.3.8 |
| BH1750 | Christopher Laws | 1.3.0 |

Arduino CLI can compile with the matching board settings:

```powershell
arduino-cli compile --fqbn esp32:esp32:esp32s3:UploadSpeed=115200,USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CPUFreq=240,UploadMode=default .\HyGrow_IoT.ino
```

## Using the dashboard

- **Dashboard:** view current readings and device connection state. A green
  sensor dot means a healthy real reading; purple means simulated Demo Mode;
  red means a read error; gray means disabled or device offline. A waiting
  sensor uses amber until its first successful reading or when its last sample
  becomes stale. A missing or failed
  reading shows `--` instead of an old value.
- **Sensor pages:** see a sensor's reading, pin, state, Demo Mode switch, and
  power switch. A sensor can be enabled yet still have a read error.
- **Calibration:** use the one-point TDS and two-point pH guides, but only
  after a healthy real reading.
  Demo, disabled, failed, stale, and offline sensors cannot be calibrated.
  The pH guide captures raw probe voltage, so it also works before the first
  calibration. Graph history contains completed sensor cycles; CSV exports
  retain sample identity and sensor state, with blanks for missing values.
- **Settings:** change the device password, Demo Mode, sensor hardware, and readings intervals. On unenrolled boards, you can also change Wi-Fi here. Enrolled boards use **Settings → Manage devices** in HyGrow for Wi-Fi and owner changes. The **Unsaved settings** control lets you review and save or discard each pending section.
- **Terminal:** search device messages and filter warnings/errors. Consecutive
  repeats collapse with a count, and timestamps show time since device startup.
  Pause freezes the view while retaining incoming messages; Resume catches up.
  Copy visible works over local HTTP and respects filters. The browser retains
  up to 200 grouped rows from a bounded 800-event window; the device replays its
  latest 40 messages in one batch after login. Serial uses the same readable
  time, severity and Device/Sensors labels.

Global Demo Mode simulates every sensor and requires a reboot to apply.
Turning it off leaves all sensors enabled. Individual sensor pages also have
a Demo Mode switch for that sensor. The dashboard reports **rebooting** and
then **reconnected** when a requested restart completes. A banner explains
reconnect attempts if the board remains offline. You can close the connecting
screen to inspect the offline dashboard; device actions still need a live
connection.

**Bluetooth pairing and network recovery.** Hold BOOT for 3 seconds and
release it to turn pairing mode on or off. The onboard status light blinks
green while pairing is open. The window closes automatically after 5 minutes.
An enrolled board also opens a recovery window after losing Wi-Fi. Select it
in HyGrow and choose **Keep saved Wi-Fi** or **Connect to a new Wi-Fi network**.
Enter the device access password. Change that password in the board’s
**Connection settings** while near it, using Bluetooth. Keeping saved Wi-Fi
requires firmware 3.2.11 or later.

Hold BOOT for 30 seconds and release it to clear Wi-Fi, cloud credentials,
and on-board ownership, restore the Web Doctor password to `hygrowadmin`,
and start a fresh pairing window.
The device UID, pins and calibration are preserved. The next successful
online claim rotates the cloud ownership and credentials.

On an unenrolled board, leave the Wi-Fi password field blank in Settings to
retain the saved value. Changing the dashboard admin password
requires the current password. From firmware 3.2.13, Web Doctor only reveals
passwords while you type them. It keeps saved passwords on the board.

## Paired cloud telemetry

Paired boards upload signed telemetry automatically to the HyGrow API on
Oracle. Unpaired boards keep readings local. The API issues short-lived device
tokens. The firmware keeps them in memory and requests new ones using the
enrolled board key after expiry or restart. **Settings → Readings and reports**
includes the upload interval for paired boards.

Cloud connections verify TLS certificate chains. The cloud worker starts
network time synchronization and waits for a valid clock without blocking the
local dashboard. Networks that block SNTP can prevent cloud uploads, while
local telemetry remains available. The firmware trusts Let's Encrypt's ISRG
roots for `https://hygrow-india.duckdns.org`. Use `HYGROW_SETUP_ROOT_CA` if a
different API origin needs a different CA.

An enrolled device buffers up to 24 hours of measured readings during an
outage. After a cold start, it uses uptime to record samples until its clock
synchronizes. History from that boot can then backfill with the original
capture times. If the device restarts again before synchronizing, those
untimed samples cannot be dated and will be skipped.

The app uses the latest backend receipt time to detect stale devices. A failed
sensor produces a null reading and its own health status.

Local status, dashboard updates and cloud uploads use the same completed
sensor sample. Cloud requests run on a separate worker so internet timeouts
do not hold up local updates. Inspect upload errors in Web Doctor's terminal.

### Device name and pairing

Enroll the board in the matching HyGrow backend and flash it with its HTTPS
backend URL and unique bootstrap key. Use the board's hardware ID for
enrollment. See the [backend enrollment guide](https://github.com/Keys-3/HyGrow_Software/blob/main/Backend/README.md#device-pairing-and-crop-history).

On first boot, an unowned board advertises as `HyGrow-XXXX` over Bluetooth.
Open **Settings → Manage devices** to pair in the mobile app or a supported
browser. Enter the device access password and 2.4 GHz Wi-Fi details. First pairing
requires internet so the backend can confirm the owner and issue credentials
for the board's permanent UID. Rename the board from the app without
changing its Device ID or UID.

The board sends signed readings to `/api/device-setup/telemetry`. The API
checks the board's identity and pairing generation, saves its latest reading in
PostgreSQL, and assigns measurements to the crop cycle active at capture time.
The backend queues raw readings for delivery to MongoDB, which retains them for
seven days. In Cloud mode the app reads the latest sample and history through
the API.

### Telemetry layout

```text
devices/{deviceId}
  lastUpdated      Backend receipt timestamp
  ownershipEpoch   Device ownership generation
  deviceId, hardwareId, firmwareVersion
  bootId, sampleSequence, sampledUptimeMs, sampleAgeMs, readIntervalMs
  sensorStatus     Per-sensor enabled, state and simulated flags
  temp_c, humidity, vpd_kpa, ph_val, tds_ppm, lux, water_temp_c, wl_percent
```

The firmware refreshes its sensor maps with each sample. Unavailable readings
are `null`. The local status schema reports sample timing from the board and
uses `null` for the cloud receipt timestamp.

Deploy the matching Coolify backend and app reader before flashing this firmware
for cloud use.

## Recovery and troubleshooting

| Problem | What to do |
| --- | --- |
| Change Wi-Fi | Hold BOOT for 3 seconds and release. In HyGrow, select the board, choose a new network, and enter the device access password. |
| Forgot the device access password | Hold BOOT for 30 seconds and release. Pair the board again with the setup password, then set a unique password in **Connection settings**. |
| Need a full factory reset | Use **Factory Reset** in the Web Doctor and type `RESET`. This also erases saved pins and calibration. |
| Sensor disabled after boot | Check wiring. Then use that sensor's **Reset** action in Settings or enable it and save. The firmware can disable a sensor after five failed startup attempts. |
| Dashboard missing or old | Upload the current firmware and reload Web Doctor. The `X-HyGrow-Web-Doctor-Version` response header identifies its version. |
| Filesystem mount failed | Reflash the LittleFS image. The onboard LED shows solid magenta at boot for this problem. |

### Onboard LED signals

| LED | Meaning |
| --- | --- |
| Off | All enabled sensors read successfully. |
| Solid red | Water level failed. |
| Solid yellow | Light sensor failed. |
| Solid purple | TDS failed. |
| Solid orange | DHT22 failed. |
| Solid blue | pH failed. |
| Solid cyan | Water temperature failed. |
| Fast white strobe | Two or more enabled sensors failed. |
| Solid magenta at boot | LittleFS mount failed; reflash the filesystem image. |

Disabled sensors do not count as failures.

## For future developers

### Firmware version and checks

[`VERSION`](VERSION) is the source of truth for the firmware and Web Doctor
assets. See the [IoT contributor guide](AGENTS.md) for the synchronized
version metadata and checks to run before pushing a firmware change.

Run the hardware-independent checks from the project root with Python 3, Node.js,
and a C++17 compiler available as `g++`.

```powershell
python tools/test-all.py
```

The suite exercises production firmware and Web Doctor scripts against host fixtures.
Optional [browser checks](tools/test-dashboard-browser.js) run separately with
Playwright. Use a connected board to verify sensor readings, pairing, and physical recovery.

### Regenerate web assets every time the dashboard changes

The firmware build generates both the source and gzip representations for
Web Doctor directly from the dashboard files. After editing a dashboard asset,
refresh the checked-in gzip copies and validate the bundle:

```powershell
python tools/build-web-assets.py
python tools/test-web-assets.py
```

The script checks that each regenerated gzip copy expands to the current
source. When adding or changing icon names,
update the font with [`tools/build-icon-font.py`](tools/build-icon-font.py)
first; that script requires an upstream Material Symbols font path (see its
header for the exact command).

### Where code lives

| Path | Purpose |
| --- | --- |
| [`HyGrow_IoT.ino`](HyGrow_IoT.ino) | Boot sequence and task startup |
| [`config.h`](config.h) | Sensor IDs, default pins, and intervals |
| [`example.secrets.h`](example.secrets.h) | Template for first-boot private settings |
| [`platformio.ini`](platformio.ini) | Board, libraries, and build settings |
| [`partitions.csv`](partitions.csv) | App and LittleFS flash layout |
| [`src/core/`](src/core/) | State, authentication, commands, networking, cloud sync, and sensor task |
| [`src/sensors/`](src/sensors/) | Hardware reads for each sensor |
| [`src/utils/`](src/utils/) | Onboard status LED |
| [`data/index.html`](data/index.html) | Dashboard markup |
| [`data/js/app.js`](data/js/app.js) | Dashboard state and interactions |
| [`data/css/style.css`](data/css/style.css) | Dashboard styles |
| [`data/manifest.json`](data/manifest.json) | Web app manifest |

## License

This repository has no license file yet. Add one before redistributing the
project if you want to state what others may do with the code.

## Historical connected-board verification

The 31 October 2026 bench run verified firmware 3.1.4 with the Firebase
configuration in use then. The record contains artifact hashes and LAN checks
for that setup. [October 2026 hardware verification](docs/HARDWARE_VERIFICATION_2026_10_31.json)
