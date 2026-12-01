"""Run the real water-level reader against a simulated power gate and ADC.

Requires a host C++ compiler (g++). Only Arduino hardware calls are replaced;
the production sensor source is copied unchanged into a temporary workspace.
"""

from pathlib import Path
import shutil
import subprocess
import tempfile


ARDUINO = r"""
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
using std::isnan;
constexpr int OUTPUT = 1, INPUT = 0, LOW = 0, HIGH = 1;
struct String : std::string {
    using std::string::string;
    String(int n) : std::string(std::to_string(n)) {}
    String(const std::string &text) : std::string(text) {}
};
struct Stream {
    std::string input;
    std::string output;
    size_t cursor = 0;
    int available() const { return input.size() - cursor; }
    int read() { return input[cursor++]; }
    void println(const char *message) { output += std::string(message) + '\n'; }
    template <typename... Args> void printf(const char *format, Args... args) {
        char message[160];
        std::snprintf(message, sizeof(message), format, args...);
        output += message;
    }
};
void pinMode(int, int);
void digitalWrite(int, int);
void delay(unsigned long);
uint32_t analogReadMilliVolts(uint8_t);
int analogRead(uint8_t);
"""

CONFIG = r"""
#pragma once
constexpr int S_COUNT = 6;
constexpr int LOG_INFO = 0;
"""

TEST = r"""
#include "src/core/state.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <vector>

ConfigState currentConfig;
static WaterLevelCalibration saved{};
static bool hasSavedCalibration = false;
static bool saveFails = false;
static bool powered = false;
static unsigned long now = 0, powerOn = 0, onDuration = 0, warmup = 0;
static unsigned sampleIndex = 0, pulses = 0;
static std::vector<uint32_t> samples;
static bool mutatePinsDuringPulse = false;
static bool connected = true;
int analogPull = 0;
static bool biasSeen = false;
static int expectedSignalPin = 1, expectedPowerPin = 5;

static void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}
void pinMode(int, int) {}
void webLog(uint8_t, uint8_t, const String&) {}
bool state_load_water_level_calibration(WaterLevelCalibration &calibration) {
    if (hasSavedCalibration) calibration = saved;
    return hasSavedCalibration;
}
bool state_save_water_level_calibration(const WaterLevelCalibration &calibration) {
    if (saveFails) return false;
    saved = calibration;
    hasSavedCalibration = true;
    return true;
}
void digitalWrite(int pin, int value) {
    require(pin == expectedPowerPin, "Wrong initialized power gate pin");
    if (value == HIGH) {
        require(!powered, "Probe was left powered between reads");
        powered = true; powerOn = now; biasSeen = false; ++pulses;
    } else {
        if (powered) onDuration = now - powerOn;
        powered = false;
    }
}
void delay(unsigned long ms) {
    now += ms;
    if (mutatePinsDuringPulse) { currentConfig.pin_wl = 10; currentConfig.pin_wl_power = -42; }
}
uint32_t analogReadMilliVolts(uint8_t pin) {
    require(pin == expectedSignalPin, "Wrong initialized signal pin");
    require(powered, "ADC sampled while probe was off");
    if (now - powerOn < warmup) return 0;
    if (biasSeen) return 3300; // Residual charge after the weak pull-up.
    return samples[std::min<size_t>(sampleIndex++, samples.size() - 1)];
}
int analogRead(uint8_t pin) {
    require(pin == expectedSignalPin && powered, "Bias check must run on the powered signal pin");
    biasSeen = true;
    return connected ? 240 : analogPull < 0 ? 16 : 4000;
}
static float read(std::vector<uint32_t> values, unsigned long settle = 0) {
    samples = values; sampleIndex = 0; warmup = settle;
    unsigned before = pulses;
    float percent = NAN;
    require(sensor_wl_read(percent), "Valid reading reported as failed");
    require(!powered, "Power must be off after every reading");
    require(pulses == before + 1, "Each reading must use one bounded power pulse");
    require(onDuration <= 100, "Probe energized too long for a sampling burst");
    return percent;
}
static std::string command(const char *input, uint32_t millivolts, bool expectSaved = false, bool enabled = true) {
    Stream console;
    console.input = input;
    samples = {millivolts}; sampleIndex = 0; warmup = 0;
    bool saved = false;
    while (console.available())
        saved |= sensor_wl_poll_calibration(console, enabled);
    require(saved == expectSaved, "Unexpected calibration command result");
    require(!powered, "Calibration command left the probe powered");
    return console.output;
}
int main() {
    float percent = 123;
    require(!sensor_wl_read(percent) && std::isnan(percent),
            "Uninitialized probe must not publish a false zero");
    currentConfig.pin_wl = 1; currentConfig.pin_wl_power = 5;
    sensor_wl_init();
    require(!powered, "Initialization must leave the probe unpowered");
    require(std::isnan(read({825})),
            "An uncalibrated full probe at 825 mV must not report 25 percent");
    require(command("wl status\r\n", 825).find("825 mV") != std::string::npos,
            "Status must show the measured voltage before calibration");
    require(command("wl full\r", 825).find("empty tank first") != std::string::npos,
            "Full capture must require an empty endpoint");
    require(command("wl empty\n", 125, false, false).find("enabled probe") != std::string::npos,
            "Disabled or simulated probes must not calibrate");
    require(command("wl empty\n", 125).find("Empty captured") != std::string::npos,
            "Empty capture must accept the probe's actual dry signal");
    require(command("wl full\n", 100).find("Cannot use") != std::string::npos &&
            command("wl full\n", 200).find("Cannot use") != std::string::npos &&
            command("wl full\n", 4000).find("Cannot use") != std::string::npos,
            "Reversed, narrow and out-of-range calibration pairs must be rejected");
    connected = false;
    require(command("wl full\n", 825).find("signal unavailable") != std::string::npos,
            "An open signal must not be used for calibration");
    connected = true;
    require(command("wl empty01234567890123456789wl full\n", 825).empty(),
            "An oversized input must not dispatch a command prefix or suffix");
    require(!hasSavedCalibration && std::isnan(read({825})), "A partial calibration must not publish a level");
    require(command("wl full\n", 825, true).find("calibration saved") != std::string::npos,
            "Full capture must save both measured endpoints");
    require(read({825}) == 100.0f && read({125}) == 0.0f, "Measured endpoints must map to 100 and 0 percent");

    command("wl empty\n", 150);
    saveFails = true;
    require(command("wl full\n", 1000).find("Could not save") != std::string::npos && read({825}) == 100.0f,
            "Failed persistence must leave the previous calibration active");
    saveFails = false;
    sensor_wl_init();
    require(read({825}) == 100.0f, "Saved calibration must reload after a restart");
    currentConfig.pin_wl = expectedSignalPin = 2;
    sensor_wl_init();
    require(std::isnan(read({825})), "A changed GPIO assignment must not reuse calibration");
    currentConfig.pin_wl = expectedSignalPin = 1;
    sensor_wl_init();

    mutatePinsDuringPulse = true;
    require(std::fabs(read({475}, 30) - 50.0f) < 0.01f,
            "A settings change during the pulse must not change either GPIO");
    mutatePinsDuringPulse = false;
    require(std::fabs(read({475}, 30) - 50.0f) < 0.01f,
            "Saved pins must wait for reinitialization before touching hardware");
    currentConfig.pin_wl = 1; currentConfig.pin_wl_power = 5;

    // A probe that needs 30 ms to settle must not publish its startup zero.
    require(std::fabs(read({475}, 30) - 50.0f) < 0.01f,
            "Startup transient was plotted as an empty tank");

    // First conversion is stale; later samples contain low and high glitches.
    require(std::fabs(read({0, 475, 480, 0, 470, 485, 475, 475, 3300, 475}) - 50.0f) < 0.01f,
            "Isolated ADC glitches reached telemetry");

    // Filtering within a burst must preserve real changes between cycles.
    require(std::fabs(read({195}) - 10.0f) < 0.01f,
            "A real falling level was hidden by the previous reading");
    require(read({0}) == 0.0f, "A genuinely empty tank must still report zero");
    require(read({950}) == 100.0f, "Percentage must stay within bounds");
    connected = false;
    require(!sensor_wl_read(percent) && std::isnan(percent), "Disconnected input must report unavailable");
    require(!powered && analogPull == 0, "Fault must release both probe power and the bias");
    connected = true;
    require(read({0}) == 0.0f, "A connected dry probe must recover without a reboot");
    command("wl empty 125\n", 825);
    require(command("wl full\n", 825, true).find("empty 125 mV") != std::string::npos,
            "An earlier measured dry reference must support calibrating an already-full tank");
    std::cout << "Water-level calibration, persistence, settling, glitches, real changes, and power gating passed.\n";
}
"""


def main():
    compiler = shutil.which("g++")
    if not compiler:
        raise SystemExit("Install a host g++ compiler to run water-level checks.")
    root = Path(__file__).resolve().parent.parent
    with tempfile.TemporaryDirectory(prefix="hygrow-water-level-") as folder:
        work = Path(folder)
        (work / "src" / "sensors").mkdir(parents=True)
        (work / "src" / "core").mkdir()
        shutil.copyfile(root / "src/sensors/sensor_water_level.cpp",
                        work / "src/sensors/sensor_water_level.cpp")
        shutil.copyfile(root / "src/sensors/analog_input.h", work / "src/sensors/analog_input.h")
        (work / "Arduino.h").write_text(ARDUINO)
        (work / "esp_idf_version.h").write_text('#define ESP_IDF_VERSION_MAJOR 5\n')
        (work / "driver").mkdir()
        (work / "driver" / "rtc_io.h").write_text('''#pragma once
using gpio_num_t=int;
constexpr int ESP_OK=0;
extern int analogPull;
inline int rtc_gpio_pulldown_en(gpio_num_t){analogPull=-1;return ESP_OK;}
inline int rtc_gpio_pulldown_dis(gpio_num_t){if(analogPull<0)analogPull=0;return ESP_OK;}
inline int rtc_gpio_pullup_en(gpio_num_t){analogPull=1;return ESP_OK;}
inline int rtc_gpio_pullup_dis(gpio_num_t){if(analogPull>0)analogPull=0;return ESP_OK;}
''')
        shutil.copyfile(root / "src/core/state.h", work / "src/core/state.h")
        (work / "config.h").write_text(CONFIG)
        (work / "test.cpp").write_text(TEST)
        executable = work / "water-level-test.exe"
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-I", str(work),
                        str(work / "src/sensors/sensor_water_level.cpp"),
                        str(work / "test.cpp"), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
