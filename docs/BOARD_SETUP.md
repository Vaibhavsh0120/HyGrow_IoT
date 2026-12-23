# Wire, flash, and pair a HyGrow board

[IoT overview](../README.md) · [Web Doctor](WEB_DOCTOR.md) · [Firmware and updates](FIRMWARE.md)

## What you need

- An **ESP32-S3 N16R8** board (16 MB flash, 8 MB PSRAM).
- The sensors you plan to use. You can start with **Demo Mode** before wiring
  them.
- [PlatformIO](https://platformio.org/) (recommended), or an Arduino IDE
  with the ESP32-S3 board package and the libraries listed in
  [`platformio.ini`](../platformio.ini).
- Python 3 for the Web Doctor asset tools and firmware checks.

## Default wiring

Match these defaults on the board and use the [ESP32-S3 sensor wiring diagram](ESP32-S3%20Sensor%20Wiring%20Diagram.png) when connecting each probe.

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

1. Copy [`example.secrets.h`](../example.secrets.h) to `secrets.h` in the project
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
   A blinking green light means the board is ready. If needed, hold BOOT until
   the light turns steady blue at 3 seconds, then release it. Verify the device
   access password. Choose a 2.4 GHz network from the board's scan and enter
   that network's password. On firmware 3.2.17, Bluetooth stays available
   while the board tries Wi-Fi. After a failed attempt you can refresh the
   list, correct the password or try another network. First setup needs
   internet on the phone to request ownership and on the board to confirm it.
   [Android and iOS releases](https://github.com/Keys-3/HyGrow_Software/releases/latest)
6. From a browser on the joined network, open `http://HyGrow-XXXX.local/` or
   the address printed on the serial console.

**Moving an existing board** preserves its pairing, data and calibration.
Use the existing board in **Manage devices**. A board that loses its saved
network opens Bluetooth recovery after 15 seconds. If it still has Wi-Fi,
you can start pairing from the app over Direct. An authorized phone with
the saved Direct key can change networks without internet. See the
[light signals and recovery steps](WEB_DOCTOR.md#recovery-and-troubleshooting).

PlatformIO bundles the matching Web Doctor into every firmware build. For a
routine upgrade, run the firmware upload command in step 4. This preserves
saved settings and pairing in NVS and the telemetry queue in LittleFS.

See the [Arduino IDE setup](FIRMWARE.md#using-arduino-ide) if you build outside PlatformIO.
