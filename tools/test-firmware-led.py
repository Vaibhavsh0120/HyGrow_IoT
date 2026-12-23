"""Check OTA LED timing and priority without an ESP32 or an RGB pixel."""

from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


ARDUINO = """
#pragma once
#include <cstdint>
using SemaphoreHandle_t = void *;
constexpr int portMAX_DELAY = 100;
inline SemaphoreHandle_t xSemaphoreCreateMutex() { static int mutex; return &mutex; }
inline void xSemaphoreTake(SemaphoreHandle_t, int) {}
inline void xSemaphoreGive(SemaphoreHandle_t) {}
extern uint32_t clockMs;
inline uint32_t millis() { return clockMs; }
inline void delay(uint32_t ms) { clockMs += ms; }
"""

PIXEL = """
#pragma once
#include <cstdint>
constexpr int NEO_GRB = 0, NEO_KHZ800 = 0;
extern uint32_t visible;
struct Adafruit_NeoPixel {
    uint32_t color = 0;
    Adafruit_NeoPixel(int, int, int) {}
    static uint32_t Color(uint8_t r, uint8_t g, uint8_t b) { return (uint32_t(r) << 16) | (uint32_t(g) << 8) | b; }
    void begin() {}
    void setBrightness(int) {}
    void clear() { color = 0; }
    void setPixelColor(int, uint32_t next) { color = next; }
    void show() { visible = color; }
};
"""

CASES = """
#include "src/utils/led_status.h"
#include <cassert>
#include <iostream>
uint32_t clockMs = 0, visible = 0;
constexpr uint32_t amber = 0xFFA000, yellow = 0xFFFF00, cyan = 0x00FFFF, white = 0xFFFFFF;
constexpr uint32_t blue = 0x0000FF, green = 0x00FF00, red = 0xFF0000, magenta = 0xFF00FF;

void refreshAfter(uint32_t ms, bool pairing = false) {
    clockMs += ms;
    ledUpdatePairing(pairing, clockMs);
}

int main() {
    ledStatusInit();
    ledSetSolid(255, 160, 0);
    assert(visible == amber);

    ledUpdatePairing(false, clockMs, BootHold::Release);
    assert(visible == blue);
    ledUpdatePairing(false, clockMs, BootHold::Warning);
    assert(visible == red);
    ledUpdatePairing(false, clockMs, BootHold::Reset);
    assert(visible == red);
    refreshAfter(100, true);
    ledSetPairingStatus(PairingLedStatus::Verified);
    refreshAfter(600, true);
    assert(visible == cyan);
    ledSetPairingStatus(PairingLedStatus::Joining);
    refreshAfter(0, true);
    assert(visible == blue);
    refreshAfter(150, true);
    assert(visible == 0);
    ledSetPairingStatus(PairingLedStatus::Retry);
    refreshAfter(0, true);
    assert(visible == amber);
    refreshAfter(150, true);
    assert(visible == 0);
    refreshAfter(150, true);
    assert(visible == amber);
    refreshAfter(150, true);
    assert(visible == 0);
    ledSetPairingStatus(PairingLedStatus::Paired);
    refreshAfter(2999);
    assert(visible == green);
    refreshAfter(1);
    assert(visible == amber);

    ledSetFirmwareStatus(FirmwareLedStatus::Downloading);
    assert(visible == cyan);
    refreshAfter(300, true);
    ledSetSolid(255, 255, 0);
    assert(visible == 0);
    refreshAfter(300, true);
    assert(visible == cyan);
    ledBlink(255, 0, 0, 1, 30, 30);
    assert(visible == cyan);

    ledSetFirmwareStatus(FirmwareLedStatus::Verifying);
    refreshAfter(400);
    assert(visible == white);
    ledSetFirmwareStatus(FirmwareLedStatus::Starting);
    assert(visible == blue);
    refreshAfter(150);
    assert(visible == 0);
    refreshAfter(150);
    assert(visible == blue);
    refreshAfter(150);
    assert(visible == 0);

    ledSetFirmwareStatus(FirmwareLedStatus::Succeeded);
    assert(visible == green);
    refreshAfter(3999);
    assert(visible == green);
    refreshAfter(1);
    assert(visible == yellow);

    clockMs = UINT32_MAX - 100;
    ledSetFirmwareStatus(FirmwareLedStatus::Failed);
    assert(visible == red);
    refreshAfter(250);
    assert(visible == 0);
    refreshAfter(3750, true);
    assert(visible == green);

    ledSetFirmwareStatus(FirmwareLedStatus::Verifying);
    ledFilesystemHaltSolid();
    ledSetFirmwareStatus(FirmwareLedStatus::Succeeded);
    ledBlink(0, 0, 255, 1);
    refreshAfter(5000);
    assert(visible == magenta);

    std::cout << "OTA LED phase timing, priority, and normal status restoration passed.\\n";
}
"""


def main():
    root = Path(__file__).resolve().parent.parent
    compiler = shutil.which("g++")
    if not compiler:
        raise SystemExit("Install g++ to run the OTA LED checks.")

    with TemporaryDirectory(prefix="hygrow-firmware-led-") as work_dir:
        work = Path(work_dir)
        source = work / "src/utils"
        source.mkdir(parents=True)
        for name in ("led_status.cpp", "led_status.h"):
            shutil.copyfile(root / "src/utils" / name, source / name)
        (work / "Arduino.h").write_text(ARDUINO, encoding="utf-8")
        (work / "config.h").write_text("constexpr int PIN_RGB_LED = 48, S_COUNT = 6;\n", encoding="utf-8")
        (work / "Adafruit_NeoPixel.h").write_text(PIXEL, encoding="utf-8")
        (work / "test.cpp").write_text(CASES, encoding="utf-8")
        executable = work / "test.exe"
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-I", str(work),
                        str(work / "test.cpp"), str(source / "led_status.cpp"), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
