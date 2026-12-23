#include "led_status.h"
#include "../../config.h"
#include <Adafruit_NeoPixel.h>

Adafruit_NeoPixel pixel(1, PIN_RGB_LED, NEO_GRB + NEO_KHZ800);

// The sensor, network and BOOT tasks share the onboard NeoPixel across cores.
static SemaphoreHandle_t ledMutex = nullptr;
static uint32_t sensorColor = 0;
static uint32_t displayedColor = 0;
static uint32_t pairingColor = 0;
static uint32_t pairingStartedAt = 0;
static bool pairingActive = false;
static PairingLedStatus pairingStatus = PairingLedStatus::Ready;
static uint8_t activeSignals = 0;
static bool filesystemHalted = false;
static FirmwareLedStatus firmwareStatus = FirmwareLedStatus::Idle;
static uint32_t firmwareStatusStartedAt = 0;
constexpr uint32_t firmwareResultDurationMs = 4000;

static void ledLock() {
    if (ledMutex) xSemaphoreTake(ledMutex, portMAX_DELAY);
}
static void ledUnlock() {
    if (ledMutex) xSemaphoreGive(ledMutex);
}

static void showColorLocked(uint32_t color) {
    if (displayedColor == color) return;
    pixel.setPixelColor(0, color);
    pixel.show();
    displayedColor = color;
}

static void showStatusLocked() {
    if (filesystemHalted) {
        showColorLocked(pixel.Color(255, 0, 255));
        return;
    }

    const uint32_t elapsed = millis() - firmwareStatusStartedAt;
    if (elapsed >= firmwareResultDurationMs &&
        (firmwareStatus == FirmwareLedStatus::Succeeded || firmwareStatus == FirmwareLedStatus::Failed)) {
        firmwareStatus = FirmwareLedStatus::Idle;
    }
    const uint32_t pulse = elapsed % 1200;
    switch (firmwareStatus) {
        case FirmwareLedStatus::Downloading:
            showColorLocked(elapsed % 600 < 300 ? pixel.Color(0, 255, 255) : 0);
            break;
        case FirmwareLedStatus::Verifying:
            showColorLocked(pixel.Color(255, 255, 255));
            break;
        case FirmwareLedStatus::Starting:
            showColorLocked(pulse < 150 || (pulse >= 300 && pulse < 450) ? pixel.Color(0, 0, 255) : 0);
            break;
        case FirmwareLedStatus::Succeeded:
            showColorLocked(pixel.Color(0, 255, 0));
            break;
        case FirmwareLedStatus::Failed:
            showColorLocked(elapsed % 500 < 250 ? pixel.Color(255, 0, 0) : 0);
            break;
        case FirmwareLedStatus::Idle:
            if (activeSignals == 0) showColorLocked(pairingActive ? pairingColor : sensorColor);
            break;
    }
}

static void showSignalLocked(uint32_t color) {
    if (filesystemHalted || firmwareStatus != FirmwareLedStatus::Idle) showStatusLocked();
    else showColorLocked(color);
}

// Color Map matching your specification:
// Red(WL), Yellow(LIGHT), Purple(TDS), Orange(DHT), Blue(PH), Cyan(WTEMP)
const uint32_t ERROR_COLORS[] = {
    pixel.Color(255, 0, 0),     // S_WL
    pixel.Color(255, 255, 0),   // S_LIGHT
    pixel.Color(128, 0, 255),   // S_TDS
    pixel.Color(255, 80, 0),    // S_DHT
    pixel.Color(0, 0, 255),     // S_PH
    pixel.Color(0, 255, 255)    // S_WTEMP
};

void ledStatusInit() {
    if (!ledMutex) ledMutex = xSemaphoreCreateMutex();
    ledLock();
    pixel.begin();
    pixel.setBrightness(30); // Keep low to avoid blinding
    pixel.clear();
    pixel.show();
    ledUnlock();
}

void ledSetSolid(uint8_t r, uint8_t g, uint8_t b) {
    ledLock();
    sensorColor = pixel.Color(r, g, b);
    showStatusLocked();
    ledUnlock();
}

void ledStatusOff() {
    ledSetSolid(0, 0, 0);
}

void ledSetPairingStatus(PairingLedStatus status) {
    ledLock();
    if (pairingStatus != status) {
        pairingStatus = status;
        pairingStartedAt = millis();
    }
    ledUnlock();
}

void ledUpdatePairing(bool open, uint32_t now, BootHold hold) {
    ledLock();
    if (open && !pairingActive) pairingStartedAt = now;
    const uint32_t elapsed = now - pairingStartedAt;
    if (pairingStatus == PairingLedStatus::Paired && elapsed >= 3000)
        pairingStatus = PairingLedStatus::Ready;
    pairingActive = open || hold != BootHold::None || pairingStatus == PairingLedStatus::Paired;
    const uint32_t pulse = elapsed % 1200;
    switch (hold) {
        case BootHold::Holding: pairingColor = now % 400 < 200 ? pixel.Color(255, 160, 0) : 0; break;
        case BootHold::Release: pairingColor = pixel.Color(0, 0, 255); break;
        case BootHold::Warning: pairingColor = now % 300 < 150 ? pixel.Color(255, 0, 0) : 0; break;
        case BootHold::Reset: pairingColor = pixel.Color(255, 0, 0); break;
        case BootHold::None:
            switch (pairingStatus) {
                case PairingLedStatus::Ready:
                    pairingColor = elapsed % 1000 < 500 ? pixel.Color(0, 255, 0) : 0; break;
                case PairingLedStatus::Verified: pairingColor = pixel.Color(0, 255, 255); break;
                case PairingLedStatus::Joining:
                    pairingColor = elapsed % 300 < 150 ? pixel.Color(0, 0, 255) : 0; break;
                case PairingLedStatus::Retry:
                    pairingColor = pulse < 150 || (pulse >= 300 && pulse < 450) ? pixel.Color(255, 160, 0) : 0; break;
                case PairingLedStatus::Paired: pairingColor = pixel.Color(0, 255, 0); break;
            }
            break;
    }
    showStatusLocked();
    ledUnlock();
}

void ledSetFirmwareStatus(FirmwareLedStatus status) {
    ledLock();
    const uint32_t now = millis();
    if (firmwareStatus != status) {
        firmwareStatus = status;
        firmwareStatusStartedAt = now;
    }
    showStatusLocked();
    ledUnlock();
}

void ledBlink(uint8_t r, uint8_t g, uint8_t b, uint8_t times, uint16_t onMs, uint16_t offMs) {
    ledLock();
    ++activeSignals;
    ledUnlock();
    for (uint8_t i = 0; i < times; i++) {
        ledLock();
        showSignalLocked(pixel.Color(r, g, b));
        ledUnlock();
        delay(onMs);
        ledLock();
        showSignalLocked(0);
        ledUnlock();
        delay(offMs);
    }
    ledLock();
    --activeSignals;
    showStatusLocked();
    ledUnlock();
}

void ledCycleErrors(const bool sensorErrors[], const bool sensorEnabled[]) {
    static uint8_t cycleIndex = 0;
    static unsigned long lastCycleTime = 0;

    // Cycle to the next broken sensor color every 500ms
    if (millis() - lastCycleTime > 500) {
        lastCycleTime = millis();

        uint8_t checked = 0;
        while(checked < S_COUNT) {
            cycleIndex = (cycleIndex + 1) % S_COUNT;
            if (sensorEnabled[cycleIndex] && sensorErrors[cycleIndex]) {
                ledLock();
                sensorColor = ERROR_COLORS[cycleIndex];
                showStatusLocked();
                ledUnlock();
                return;
            }
            checked++;
        }
    }
}

// Fast solid-white strobe (150ms on/off) for "2+ enabled sensors failed at
// once". Deliberately not one of the per-sensor ERROR_COLORS and deliberately
// faster than ledCycleErrors()'s 500ms per-color dwell time, so a single
// glance tells you "multiple failures" apart from "one sensor is down" —
// you don't have to sit and watch a color-cycle to count how many sensors
// are unhappy. Same non-blocking, self-timed-off-millis() shape as
// ledCycleErrors() so it's a drop-in per-cycle call from sensorTaskLoop().
void ledMultiSensorFailure() {
    static bool on = false;
    static unsigned long lastToggle = 0;

    if (millis() - lastToggle > 150) {
        lastToggle = millis();
        on = !on;
        const uint8_t level = on ? 255 : 0;
        ledSetSolid(level, level, level);
    }
}

// Solid magenta — used ONLY for "LittleFS mount failed at boot" (setup()
// halt loop). Intentionally NOT reused for any runtime error: every runtime
// signal above is either a specific sensor color or the white multi-failure
// strobe, so solid magenta is reserved to mean exactly one thing —
// "filesystem missing, sensors were never even checked, re-flash the
// filesystem image" — and nothing else on this board ever produces it.
// Call once (not in a loop) — it just sets the pixel and returns.
void ledFilesystemHaltSolid() {
    ledLock();
    filesystemHalted = true;
    showStatusLocked();
    ledUnlock();
}
