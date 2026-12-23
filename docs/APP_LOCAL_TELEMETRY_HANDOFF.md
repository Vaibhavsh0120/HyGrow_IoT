# HyGrow app integration: local discovery and sensor status

Firmware: **3.2.19**, telemetry schema: **1**, discovery protocol: **1**.

[IoT overview](../README.md) · [Board setup](BOARD_SETUP.md) · [Cloud telemetry](#paired-cloud-telemetry)

Firmware 3.2.6 and later let the configured HTTPS HyGrow origin read the paired
LAN status route after the browser grants local network access. The LAN request
proof and encrypted telemetry response are required for both browser and native
clients. The onboard **Live Calibration** page accepts links for water level, TDS, and pH.
Firmware 3.2.15 and later also support `#settings` and `#sensor-settings` for
the Settings page and its Sensor hardware section.
Firmware 3.2.12 and later also send `telemetry_boot_id` in Web Doctor's
`auth_status` frame. It matches the paired LAN status `bootId`. Web Doctor
uses the numeric `boot_id` to detect restarts. The hosted app opens Web Doctor
on its own page for calibration.

Firmware 3.2.7 also advertises `<deviceId>.local` on paired boards. The shorter
`hygrow-<last-four>.local` name remains available. Use the full device ID for
automatic connection when available and verify the response with the selected
device's key for either name.

This handoff describes the firmware interfaces used by the HyGrow app.

## Message to the app developer

Unenrolled boards answer IPv4 UDP discovery on **39400** and serve read-only
JSON at **`http://<device-ip>:80/status`**. Paired boards use Bonjour and an
encrypted status exchange. Both local transports work on reachable Wi-Fi
without internet. Paired boards also have an authenticated cloud snapshot
for remote access. Track internet reachability and LAN reachability separately.
Use the contract below to match replies to the selected device.

The firmware samples sensors once per configured cycle. Local status, the
embedded dashboard, and paired backend uploads use the same completed
sample. The cloud may hold an older sample because its upload cadence differs
from sensor sampling. Unpaired boards keep readings local.

## 1. Find a device

Open an IPv4 UDP socket on the **Wi-Fi interface**, bind to a temporary source
port, enable broadcast, and keep that socket open for replies. Send UTF-8 JSON
to the Wi-Fi subnet's broadcast address at port **39400**. Example:
`192.168.0.255:39400` for a `192.168.0.0/24` network. Compute the actual address
from the interface IP and netmask; the network may use another range or mask.
Limited broadcast `255.255.255.255:39400` also works on networks that allow it.

```json
{"type":"hygrow_discover","version":1,"requestId":"scan_7fd94"}
```

`requestId` is required for JSON requests: **1–64 ASCII letters, digits, `_` or
`-`**. A UUID works. Optional `deviceId` filters replies to one board:

```json
{"type":"hygrow_discover","version":1,"requestId":"scan_7fd94","deviceId":"esp32-aabbccddeeff"}
```

Requests must fit in **256 bytes**. The exact text `Where is IoT?` is supported
for manual diagnostics; its reply has an empty `requestId`. Use JSON in the app
for correlation.

The device **unicasts** a JSON reply from UDP 39400 to your socket's source IP
and source port, through the same network interface:

```json
{
  "type": "hygrow_announce",
  "version": 1,
  "requestId": "scan_7fd94",
  "deviceId": "esp32-aabbccddeeff",
  "hardwareId": "esp32-aabbccddeeff",
  "firmwareVersion": "3.2.19",
  "ip": "192.168.0.42",
  "port": 80,
  "statusPath": "/status",
  "statusUrl": "http://192.168.0.42/status"
}
```

Collect replies for about **2 seconds**, with up to three transmissions spaced
**500 ms** apart. The device admits at most **five eligible requests per second
in total**, including malformed probes and probes for other devices. Deduplicate
by `hardwareId`; match the selected `deviceId`, echoed `requestId`, reply source
IP, port and protocol version. Fetch `/status` and verify its `deviceId` and
`hardwareId` agree before selecting that endpoint. IDs are identifiers, not
cryptographic device authentication.

`deviceId` and `hardwareId` both carry this firmware's stable, eFuse-derived
ID. Store a human-readable display name separately. Discovery resolves the
current station address for every reply, including DHCP changes. UDP and the
public `/status` route are for legacy, unenrolled boards.

## 2. Read the latest sample

```http
GET /status HTTP/1.1
Host: 192.168.0.42
```

The response is HTTP **200**, `Content-Type: application/json`, with
`Cache-Control: no-store, max-age=0`. GET and OPTIONS have read-only CORS support.
This route needs no dashboard login. It exposes telemetry and device identity.
Credentials, configuration, and device controls use separate interfaces.

Example values below are illustrative, not measurements from a physical board:

```json
{
  "schemaVersion": 1,
  "deviceId": "esp32-aabbccddeeff",
  "hardwareId": "esp32-aabbccddeeff",
  "bootId": "c9573122a7152930",
  "firmwareVersion": "3.2.19",
  "sampleSequence": 42,
  "sampledUptimeMs": 84000,
  "sampleAgeMs": 350,
  "readIntervalMs": 2000,
  "uptime_s": 84,
  "tds_ppm": 950.25,
  "temp_c": 24.5,
  "humidity": 62,
  "water_temp_c": 22,
  "lux": 450,
  "wl_percent": 65,
  "ph_val": 6.2,
  "ph_voltage_mv": null,
  "vpd_kpa": 1.15,
  "tds_comp_using_fake_water_temp": false,
  "sensorStatus": {
    "water_level": {"enabled": true, "simulated": false, "state": "healthy"},
    "light": {"enabled": true, "simulated": false, "state": "healthy"},
    "tds": {"enabled": true, "simulated": false, "state": "healthy"},
    "dht": {"enabled": true, "simulated": false, "state": "healthy"},
    "ph": {"enabled": true, "simulated": true, "state": "healthy"},
    "water_temp": {"enabled": true, "simulated": false, "state": "healthy"}
  }
}
```

| Field | Unit / meaning |
| --- | --- |
| `tds_ppm` | TDS in ppm |
| `temp_c` | Air temperature in °C |
| `humidity` | Relative humidity in % |
| `water_temp_c` | Water temperature in °C |
| `lux` | Light level in lux |
| `wl_percent` | Water level in %, based on the installed probe's empty and full calibration |
| `ph_val` | pH |
| `ph_voltage_mv` | Additive calibration field: calibrated ADC millivolts for a healthy real pH sample; null while simulated/unavailable |
| `vpd_kpa` | Derived from DHT temperature/humidity, in kPa |

All eight display keys and the raw calibration key always exist. **Unavailable readings are `null`, never fake zero
or the previous good value.** Disabled, waiting and failed sensors give null;
nonfinite numerical values also give null. DHT failure invalidates air
temperature, humidity and VPD together. Handle zero as a valid number.
An enabled real water-level probe that responds before calibration reports
`waiting` with a null `wl_percent`. An open signal reports `failing`.
Authenticated Web Doctor receives `wl_voltage_mv` even before calibration.

Each sensor's `state` is `disabled`, `waiting`, `healthy` or `failing`.
`simulated` distinguishes demo readings; demo readings still travel through
all transports. When `tds_comp_using_fake_water_temp` is true, real TDS used a
neutral 25 °C compensation value because usable real water temperature was
unavailable. Show that limitation with the TDS reading.

The embedded dashboard uses the sample's health and simulation metadata, keeps
one aligned 20-cycle history, and starts a new graph window on reboot or a
simulation change. Its pH wizard uses raw millivolts rather than reconstructing
voltage from a clipped pH display; simulated/stale readings cannot calibrate.
The raw field is additive under schema 1. App clients may ignore it unless they
implement calibration.

`bootId` changes on reboot. `sampleSequence` advances after each **completed**
cycle, even when all sensors are disabled or values repeat. `sampledUptimeMs`
is monotonic uptime when the cycle finished; it is not an epoch timestamp.
`sampleAgeMs` is the age of that completed cycle at HTTP response creation.
These uptime values use the ESP32's 64-bit timer.

Before the first completed cycle, `sampleSequence` and `sampledUptimeMs` are
zero, `sampleAgeMs` is null and enabled sensors report `waiting`. HTTP 200 at
startup does not imply that sensors have produced measurements yet. A stalled
sensor task can leave HTTP working; increasing sample age reveals that state.

## 3. Transport and freshness behavior to implement

1. On foreground entry or Wi-Fi change, try the cached IP with a **2-second**
   request timeout and validate identity. Rediscover if it fails or identity
   changes. Also try local access when internet is available; local availability
   must not depend on a global "internet connected" flag.
2. Poll with one request in flight at a time, no faster than
   **`max(2000, readIntervalMs)` ms**. Stop polling and discovery in the
   background. A larger configured sensor interval does not become faster
   through more HTTP requests.
3. Deduplicate samples by `(hardwareId, bootId, sampleSequence)`. Refresh
   transport freshness on successful requests, but never manufacture a new
   sample when only `uptime_s` or `sampleAgeMs` changed. Reset sequence tracking
   when `bootId` changes.
4. Treat a completed cycle as stale after a product-selected threshold; a
   starting policy is `max(10000, 3 * readIntervalMs)` ms. This threshold is an
   app recommendation, not a firmware constant. Sensor failure is separate
   from transport failure and from sample staleness.
5. After consecutive HTTP failures, rediscover and retry with capped delays
   such as 2, 4, 8 and 15 seconds. Resume normal polling after success. Don't
   scan all `192.168.*` IPs or broadcast on every sensor poll.
6. If local access to a paired device is unavailable, use the authenticated
   HyGrow Cloud snapshot. Mark cached readings as stale when neither
   transport provides a fresh sample.

The effective defaults are **2 seconds** for sensor reads, dashboard refresh,
and device status updates, and **10 seconds** for the paired upload interval.
Saved intervals override these defaults within the **2–60 second** range.
Saved hardware settings take effect after a restart and appear after the next
completed sample.

Paired boards send signed telemetry to the HyGrow backend. The Coolify API
issues short-lived device tokens and accepts signed renewals. The firmware
uses those tokens for paired cloud uploads. The backend stores the latest
snapshot in PostgreSQL with the current ownership generation and its receipt
timestamp in `lastUpdated`. It assigns measurements to the crop cycle active
at capture and queues raw samples for MongoDB delivery. Unpaired boards
provide local readings only.

Cloud `sampleAgeMs` is the sample age at backend receipt. The
`sampledUptimeMs` field is the device uptime at capture. Use `lastUpdated`
for remote reachability. For sample age, add elapsed time
since `lastUpdated` to the stored `sampleAgeMs`. "Online" is the last upload's
state. Use the receipt timestamp to decide whether it is current. Handle
additive sensor status and provenance fields while preserving device and owner
authorization in the API.

## 4. Mobile and web integration constraints

- **Wi-Fi with no internet:** keep local sockets/HTTP bound to Wi-Fi when the
  operating system prefers cellular for internet traffic. Both devices must
  remain on the same reachable subnet; guest isolation, a VPN or router
  broadcast filtering can prevent discovery. Enrolled boards use Bonjour
  `_hygrow._tcp` and an encrypted status exchange. A disconnected board
  uses Bluetooth for Wi-Fi recovery.
- **iOS/iPadOS:** add `NSLocalNetworkUsageDescription` and handle permission
  denial. Custom UDP broadcast requires the networking multicast entitlement
  in the signed app. See [Apple's local network privacy guidance](https://developer.apple.com/documentation/technotes/tn3179-understanding-local-network-privacy)
  and [broadcast/multicast entitlement guidance](https://developer.apple.com/news/?id=0oi77447).
  Validate local plain HTTP against the app's App Transport Security policy on
  real devices.
- **Android:** declare `INTERNET`, support local HTTP through an appropriate
  [Network Security Configuration](https://developer.android.com/privacy-and-security/security-config),
  and handle target-dependent local network permissions. For apps targeting
  Android 17 / SDK 37+, declare and request `ACCESS_LOCAL_NETWORK` before UDP
  or HTTP LAN access. Lower targets retain implicit LAN access via `INTERNET`;
  Android 16's opt-in protection uses `NEARBY_WIFI_DEVICES`. See the current
  [Android local network permission documentation](https://developer.android.com/privacy-and-security/local-network-permission).
- **Native builds:** use a maintained native UDP/socket implementation
  compatible with the app's actual framework/version. Verify support in the
  signed build; don't assume a preview client provides the needed module or
  entitlement.
- **Browser builds:** supported browsers discover the selected paired board
  using its `.local` hostnames. Direct requires Local Network Access permission.
  Use Cloud when the browser cannot reach the board.

The legacy `/status` endpoint is read-only and available over local HTTP on
unenrolled boards. The paired `/api/owned-status` endpoint requires a signed
request and encrypts the reply. Keep both endpoints on the local network.
Device IDs and discovery responses identify a candidate; the paired reply
authenticates it. Board settings and commands use Web Doctor’s own login.
Firmware 3.2.13 limits browser WebSocket connections to the board’s own page
and no longer returns saved passwords through Web Doctor.

Firmware 3.2.14 adds the saved SSID to the encrypted paired response. HyGrow
can request a password reveal on the same network after opening the physical
setup window and verifying the device access password. Normal telemetry and
Web Doctor configuration never include the saved password.

### Bluetooth setup and Wi-Fi changes in 3.2.17

The identity characteristic adds `bleSession: 1`. The previous single-write
configuration flow remains available. The old unauthenticated networks
characteristic returns an empty list. Use the write and reply characteristics
for verified setup. The app writes one newline-terminated JSON request in
chunks, then polls the reply characteristic. Each read snapshots a complete
encrypted response across ATT fragments. Legacy notifications may contain
only a prefix.

1. Send `action: "verify"` with an encrypted `wifi` object containing
   `action: "verify"`, the connection's `challenge`, the advertised
   `ownershipEpoch` and `adminPassword`. Existing owners use the Direct key.
   For a new claim include the backend's `sealed` object and use its pairing
   key. Verification returns an encrypted `verified` response with sequence 0.
2. Send `action: "session"` with `wifi` encrypted under the same key.
   Include the same challenge, increasing integer `seq` and `command`.
   The reply is an authenticated envelope with challenge, sequence and state.
   Check the challenge and sequence before using it. Disconnect invalidates
   the session. Authenticated requests refresh the 5-minute idle window.
3. Run `rescan`, then poll `networks` until `scanning` is false or absent.
   Follow the `next` offset until null. Pages carry `ssid`, `rssi` in dBm
   and `secure`. The snapshot spans multiple 512-byte GATT values.
4. Use `join` with `ssid` and `password`, or only `useSavedWifi: true`.
   Poll `status` for `joining`, `pending` (claim confirmation), `error` with a
   retry code or `paired`. The last authenticated result remains readable
   for up to 4 seconds after pairing closes. A failed join preserves the
   owner, previous Wi-Fi and verified session. `identify` flashes the board.
   `stop` ends setup, except while a cloud ownership commit is in flight.
5. Status reports sample age in milliseconds as `age` and array `v` in this
   order — air °C, humidity %, water °C, TDS ppm, lux, pH, water level %,
   VPD kPa. Unavailable values are null. On 3.2.17 use these as setup
   previews because the frame cannot distinguish simulated values.
   Regular sample storage and upload continue through the telemetry pipeline.

Encrypted Direct status adds `pairingMode`, `pairingChallenge`, `wifiSsid`
and `wifiRssi`. For an explicit LAN change use proof purpose
`lan-pairing-v1` with the usual device ID, epoch and nonce. Include
`pairingAccess` encrypted under the Direct key with that nonce,
`adminPassword`, `challenge` from Direct status and action `start_pairing`
or `stop_pairing`. The challenge rotates after acceptance and expires in
2 minutes. A LAN-opened window never enables saved Wi-Fi password reveal.

### Measured Bluetooth readings in 3.2.18

The verified `status` reply keeps `bleSession: 1` compatibility and adds four
fields within the existing encrypted GATT value.

| Key | Meaning |
| --- | --- |
| `m` | True when every numeric value in `v` comes from a healthy physical sensor. Simulated, disabled, failing, pending and nonfinite readings are null. TDS is also null when compensation used a fallback temperature. |
| `w` | The board's Wi-Fi station has connected. Internet and cloud access require separate checks. |
| `i` | Configured sample interval in milliseconds, from 2,000 to 60,000. |
| `s` | Sample sequence for this boot. Before the first sample `s` is zero and `age` is null. |

Require `m: true` for measured dashboard readings. Use the reported age plus
time since receipt to detect stale readings. A new poll can carry the same
sample. Never replace a missing measurement with zero. On oversized error
frames the board can omit `s`, then `i`, to preserve the error code. If a
numeric value still exceeds the frame budget it becomes null. The device
keeps all eight positions and limits plaintext to 210 bytes before encryption.

An authorized dashboard can issue `stop` when `w` changes from false to true.
An existing Wi-Fi connection does not interrupt manual network changes.
An explicit successful join still closes pairing.

### Wi-Fi retries and device access in 3.2.19

When both the selected network and password match the live saved connection,
the board keeps that connection. Changed credentials require a fresh IP event
on the selected network before the board saves them. The old network stays
available for recovery if the attempt fails.

Five consecutive wrong device access passwords trigger a 30-second cooldown.
Bluetooth returns `state: "error"` and `code: "access_cooldown"`. Direct
requests that require the password return HTTP 429 with `Retry-After: 30`.
Wait before asking for another password. The counter resets on success.

## 5. Firmware efficiency changes and validation

- A short critical section publishes/copies a completed snapshot across cores;
  hardware reads and JSON generation happen outside that lock.
- Pairing and paired telemetry use a separate cloud worker. The local
  dashboard and LAN status continue responding during cloud requests.
- The board renews its device token as needed. Coolify access tokens are
  kept in memory and renewed with a signed request after reboot. Enrolled
  devices can buffer up to 24 hours of measured samples for backfill after
  a network outage.
- Paired uploads run automatically. Web Doctor shows their status and offers
  an upload interval in **Settings → Readings and reports**.
- Discovery uses the core's asynchronous UDP implementation, bounded requests,
  same-subnet source checks and a response budget. The wildcard listener resolves
  the receiving interface afresh and retries a failed initial bind every 5s.

Run from the IoT directory:

```powershell
python tools/test-all.py
pio run -e esp32-s3-n16r8
pio run -e esp32-s3-n16r8 -t buildfs
```

The host checks execute production C++ with ESP32/network primitives simulated.
They cover completed snapshot publication, nulls and demo flags, request
validation, rate limits, HTTP/cache/CORS, STA/AP/DHCP replies, and the
separation of local networking from the paired cloud worker.

PlatformIO bundles matching Web Doctor assets into the firmware before
compilation. A firmware upload updates both. Check the
`X-HyGrow-Web-Doctor-Version` header on a dashboard response to confirm the
served version. LittleFS holds the telemetry queue and is initialized during
first setup.
`tools/test-dashboard-browser.js` adds real DOM/browser regressions against a
local static server with mocked device traffic; it requires Playwright.
The host checks use simulated inputs. Verify radio behavior, sensor accuracy,
and device performance on the target setup. Cloud requests
verify TLS certificate chains and wait for network time before sending
credentials. The Coolify origin uses the ISRG X1/X2 roots.
SNTP is nonblocking; unavailable time or a rejected certificate keeps cloud
uploads offline while local telemetry continues. Trust roots require maintenance
before expiry/rotation. Physical TLS and WAN recovery still need hardware tests.

After flashing, use the read-only probe:

```powershell
python tools/probe-local-device.py --broadcast 192.168.0.255
python tools/probe-local-device.py --bind 192.168.0.10 --broadcast 192.168.0.255
python tools/probe-local-device.py --ip 192.168.0.42
```

On hardware, verify: router WAN disconnected while LAN remains available;
paired uploads and backlog recovery after WAN returns; a changed DHCP lease;
two boards answering; sensor disconnect/null/demo behavior; phone permission
denial; and status/dashboard responsiveness during cloud
timeouts. Check free heap and task stack high-water marks during that soak test.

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

The app uses backend receipt time to detect stale devices. A separate cloud
worker keeps local updates responsive during internet timeouts. Check
[Web Doctor](WEB_DOCTOR.md#using-the-dashboard) for upload errors.

### Startup and ownership

On startup the board restores its saved configuration and derives its device
ID from the factory eFuse MAC. An unenrolled board with saved Wi-Fi settings
offers read-only LAN status. An enrolled board resumes a saved owner or
pending claim, or opens Bluetooth setup for a new claim. First pairing
requires internet so the HyGrow API can confirm ownership.

A firmware-only USB upload preserves the device ID and saved pairing.
[Recovery and troubleshooting](WEB_DOCTOR.md#recovery-and-troubleshooting)

### Device name and pairing

The board uses its hardware ID for enrollment. It advertises as `HyGrow-XXXX`
over Bluetooth before pairing. Renaming it in the app preserves its Device ID
and UID. [Enrollment and first pairing](BOARD_SETUP.md#first-setup)

The board sends signed readings to `/api/device-setup/telemetry`. The API
checks the board's identity and pairing generation, saves its latest reading in
PostgreSQL, and assigns measurements to the crop cycle active at capture time.
The backend queues raw readings for delivery to MongoDB, which retains them for
seven days. In Cloud mode the app reads the latest sample and history through
the API.

### Telemetry layout

The cloud snapshot includes device identity, the readings and health fields
described in the [local sample](#2-read-the-latest-sample), and two backend
fields. `ownershipEpoch` identifies the current pairing generation.
`lastUpdated` records when the backend received that sample. Compact LAN
status uses board timing and sets `lastUpdated` to `null`.

Deploy the matching Coolify backend and app reader before flashing this firmware
for cloud use.
