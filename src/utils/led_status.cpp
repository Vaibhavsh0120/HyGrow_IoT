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
static uint8_t activeSignals = 0;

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
    if (activeSignals == 0) showColorLocked(pairingActive ? pairingColor : sensorColor);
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

void ledUpdatePairing(bool open, uint32_t now) {
    ledLock();
    if (open && !pairingActive) pairingStartedAt = now;
    pairingActive = open;
    const bool lit = open && (now - pairingStartedAt) % 1000 < 500;
    pairingColor = lit ? pixel.Color(0, 255, 0) : 0;
    showStatusLocked();
    ledUnlock();
}

void ledBlink(uint8_t r, uint8_t g, uint8_t b, uint8_t times, uint16_t onMs, uint16_t offMs) {
    ledLock();
    ++activeSignals;
    ledUnlock();
    for (uint8_t i = 0; i < times; i++) {
        ledLock();
        showColorLocked(pixel.Color(r, g, b));
        ledUnlock();
        delay(onMs);
        ledLock();
        showColorLocked(0);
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
    ledSetSolid(255, 0, 255);
}
