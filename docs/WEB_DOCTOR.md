# Web Doctor

[IoT overview](../README.md) · [Board setup](BOARD_SETUP.md) · [Firmware and updates](FIRMWARE.md)

Web Doctor is the browser dashboard served by the board. From the same Wi-Fi network, open the board's hostname or the address printed on its serial console. [Connect during first setup](BOARD_SETUP.md#first-setup)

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

## Calibrate the water level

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
