# Firmware maintenance and wireless updates

[IoT overview](../README.md) · [Board setup](BOARD_SETUP.md) · [Web Doctor](WEB_DOCTOR.md)

## Wireless firmware updates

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
the value in [`VERSION`](../VERSION). The workflow builds
`hygrow-esp32-s3-n16r8.bin` with the public example configuration. Validate the
release on a lab board before wider rollout, including recovery from a power
loss during download or trial boot.

## PlatformIO troubleshooting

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

## Using Arduino IDE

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

Install the dependencies from [`platformio.ini`](../platformio.ini). Before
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

## Firmware version and checks

[`VERSION`](../VERSION) is the source of truth for the firmware and Web Doctor
assets. See the [IoT contributor guide](../AGENTS.md) for the synchronized
version metadata and checks to run before pushing a firmware change.

Run the hardware-independent checks from the project root with Python 3, Node.js,
and a C++17 compiler available as `g++`.

```powershell
python tools/test-all.py
```

The suite exercises production firmware and Web Doctor scripts against host fixtures.
Optional [browser checks](../tools/test-dashboard-browser.js) run separately with
Playwright. Use a connected board to verify sensor readings, pairing, and physical recovery.

## Regenerate web assets every time the dashboard changes

The firmware build generates both the source and gzip representations for
Web Doctor directly from the dashboard files. After editing a dashboard asset,
refresh the checked-in gzip copies and validate the bundle:

```powershell
python tools/build-web-assets.py
python tools/test-web-assets.py
```

The script checks that each regenerated gzip copy expands to the current
source. When adding or changing icon names,
update the font with [`tools/build-icon-font.py`](../tools/build-icon-font.py)
first; that script requires an upstream Material Symbols font path (see its
header for the exact command).

## Where code lives

| Path | Purpose |
| --- | --- |
| [`HyGrow_IoT.ino`](../HyGrow_IoT.ino) | Boot sequence and task startup |
| [`config.h`](../config.h) | Sensor IDs, default pins, and intervals |
| [`example.secrets.h`](../example.secrets.h) | Template for first-boot private settings |
| [`platformio.ini`](../platformio.ini) | Board, libraries, and build settings |
| [`partitions.csv`](../partitions.csv) | App and LittleFS flash layout |
| [`src/core/`](../src/core/) | State, authentication, commands, networking, cloud sync, and sensor task |
| [`src/sensors/`](../src/sensors/) | Hardware reads for each sensor |
| [`src/utils/`](../src/utils/) | Onboard status LED |
| [`data/index.html`](../data/index.html) | Dashboard markup |
| [`data/js/app.js`](../data/js/app.js) | Dashboard state and interactions |
| [`data/css/style.css`](../data/css/style.css) | Dashboard styles |
| [`data/manifest.json`](../data/manifest.json) | Web app manifest |
