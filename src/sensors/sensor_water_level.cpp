/*
 * ============================================================================
 * sensor_water_level.cpp — Capacitive/Resistive Water Level Sensor
 * ============================================================================
 * Two-pin design: an analog signal pin (pin_wl) and a digital power-gate
 * pin (pin_wl_power). Most cheap water level strips are resistive and will
 * slowly corrode/electroplate their traces if left under constant voltage
 * while submerged. Gating power so the probe is only energized for the
 * short burst it takes to settle and take a reading — instead of being powered
 * 24/7 — is the standard mitigation and is what pin_wl_power is for.
 * ============================================================================
 */
#include "../core/state.h"
#include <Arduino.h>
#include <cstdlib>
#include <cstring>
#include "analog_input.h"

static constexpr int WL_MAX_CALIBRATION_MV = 3100;
static constexpr int WL_MIN_CALIBRATION_SPAN_MV = 100;

// Give the switched probe and its output time to settle. The old single
// conversion at 10ms could publish a power-on transient as an empty tank.
// A short median-filtered burst rejects isolated ADC spikes without hiding
// a genuinely empty tank or delaying changes across sensor cycles.
#define WL_SETTLE_MS 50
#define WL_SAMPLE_COUNT 9
#define WL_SAMPLE_GAP_MS 2

static bool s_wlReady = false;
static int s_signalPin = -1;
static int s_powerPin = -1;
static WaterLevelCalibration s_calibration{};
static bool s_calibrated = false;
static int s_pendingEmptyMv = -1;

static bool validEndpoints(int emptyMv, int fullMv)
{
    return emptyMv >= 0 && fullMv <= WL_MAX_CALIBRATION_MV &&
           fullMv - emptyMv >= WL_MIN_CALIBRATION_SPAN_MV;
}

static float levelPercent(int millivolts)
{
    if (!s_calibrated)
        return NAN;
    const float percent = 100.0f * (millivolts - s_calibration.emptyMv) /
                          (s_calibration.fullMv - s_calibration.emptyMv);
    return std::max(0.0f, std::min(100.0f, percent));
}

void initWaterLevel()
{
    // Pin saves require a reboot. This driver owns its initialized pins so
    // an async settings/demo change cannot redirect a pulse or strand HIGH.
    s_signalPin = currentConfig.pin_wl;
    s_powerPin = currentConfig.pin_wl_power;
    pinMode(s_powerPin, OUTPUT);
    // Keep the probe unpowered until a read is actually requested — this is
    // the whole point of the power gate (minimize time under voltage).
    digitalWrite(s_powerPin, LOW);

    pinMode(s_signalPin, INPUT);

    s_pendingEmptyMv = -1;
    s_calibrated = state_load_water_level_calibration(s_calibration) &&
                   s_calibration.signalPin == s_signalPin && s_calibration.powerPin == s_powerPin &&
                   validEndpoints(s_calibration.emptyMv, s_calibration.fullMv);
    s_wlReady = true;
    webLog(1, LOG_INFO, "Water level sensor initialized (Sig: " + String(s_signalPin) +
                             ", Pwr: " + String(s_powerPin) + ")");
    if (!s_calibrated)
        webLog(1, LOG_INFO, "Water level needs calibration. Open Web Doctor > Calibration > Water level.");
}

void sensor_wl_init()
{
    initWaterLevel();
}

static int readWaterLevelMillivolts()
{
    if (!s_wlReady)
        return -1;

    // Keep every conversion inside one bounded power pulse. Discard the
    // first conversion after power-on/channel switching, then collect a
    // burst. Cut power before filtering; the nominal on-time is ~86ms plus
    // ADC conversion time, with the probe off between sensor cycles.
    digitalWrite(s_powerPin, HIGH);
    delay(WL_SETTLE_MS);

    (void)analogReadMilliVolts(s_signalPin);
    int samples[WL_SAMPLE_COUNT];
    for (int i = 0; i < WL_SAMPLE_COUNT; i++)
    {
        samples[i] = analogReadMilliVolts(s_signalPin);
        if (i + 1 < WL_SAMPLE_COUNT)
            delay(WL_SAMPLE_GAP_MS);
    }

    // Check the powered output after acquisition so residual charge from
    // the weak pulls never enters the level sample.
    const bool connected = analog_input::isDriven(s_signalPin);
    digitalWrite(s_powerPin, LOW);
    if (!connected)
        return -1;

    // Sort this small stack buffer and use its middle value. Zero remains
    // a valid sample: sustained dry readings must still reach the graph.
    for (int i = 1; i < WL_SAMPLE_COUNT; i++)
    {
        int value = samples[i];
        int j = i - 1;
        while (j >= 0 && samples[j] > value)
        {
            samples[j + 1] = samples[j];
            j--;
        }
        samples[j + 1] = value;
    }
    return samples[WL_SAMPLE_COUNT / 2];
}

bool sensor_wl_read(float &percent, int *signal)
{
    const int millivolts = readWaterLevelMillivolts();
    if (signal) *signal = millivolts;
    percent = millivolts >= 0 ? levelPercent(millivolts) : NAN;
    return millivolts >= 0;
}

static bool canCalibrate(bool enabled)
{
    return enabled && s_wlReady && currentConfig.pin_wl == s_signalPin && currentConfig.pin_wl_power == s_powerPin;
}

bool sensor_wl_capture_calibration(bool full, bool enabled, int &emptyMv, int &millivolts, const char *&error)
{
    if (!canCalibrate(enabled))
    {
        error = "Enable the real water-level probe and reboot after changing pins or Demo Mode.";
        return false;
    }
    if (full && emptyMv < 0)
    {
        error = "Capture the empty tank first.";
        return false;
    }
    if (!full) emptyMv = -1;

    // Sample several separate power pulses to reduce the effect of a noisy burst.
    int captures[5];
    for (auto &capture : captures)
    {
        capture = readWaterLevelMillivolts();
        if (capture < 0)
        {
            error = "Water level signal unavailable. Check probe power, ground and signal wiring.";
            return false;
        }
        delay(35);
    }
    std::sort(captures, captures + 5);
    millivolts = captures[2];
    if (!canCalibrate(enabled))
    {
        error = "Probe settings changed. Reboot and capture both levels again.";
        return false;
    }
    if (!full)
    {
        if (!validEndpoints(millivolts, WL_MAX_CALIBRATION_MV))
        {
            error = "Empty signal is too high. Check probe position and wiring.";
            return false;
        }
        emptyMv = millivolts;
        return true;
    }
    if (!validEndpoints(emptyMv, millivolts))
    {
        error = "Cannot use this full reading. It must be at least 100 mV above empty and within the ADC range.";
        return false;
    }
    const WaterLevelCalibration next{static_cast<uint16_t>(emptyMv), static_cast<uint16_t>(millivolts),
                                    static_cast<uint8_t>(s_signalPin), static_cast<uint8_t>(s_powerPin)};
    if (!state_save_water_level_calibration(next))
    {
        error = "Could not save water level calibration. Capture full again.";
        return false;
    }
    s_calibration = next;
    s_calibrated = true;
    emptyMv = -1;
    return true;
}

static bool runCalibrationCommand(Stream &console, const char *command, bool enabled)
{
    const bool status = std::strcmp(command, "wl status") == 0;
    const bool empty = std::strcmp(command, "wl empty") == 0;
    const bool full = std::strcmp(command, "wl full") == 0;
    const bool reference = std::strncmp(command, "wl empty ", 9) == 0;
    if (!status && !empty && !full && !reference)
        return false;
    if (!canCalibrate(enabled))
    {
        console.println("Water level needs an enabled probe with active GPIO settings. Reboot after changing pins or Demo Mode.");
        return false;
    }
    if (reference)
    {
        const char *input = command + 9;
        char *end = nullptr;
        const long value = std::strtol(input, &end, 10);
        if (end == input || *end || value < 0 || value > WL_MAX_CALIBRATION_MV - WL_MIN_CALIBRATION_SPAN_MV)
            console.println("Enter a previously measured empty reference from 0 to 3000 mV.");
        else
        {
            s_pendingEmptyMv = static_cast<int>(value);
            console.printf("Empty reference set: %d mV. Enter wl full when the tank is full.\n", s_pendingEmptyMv);
        }
        return false;
    }
    if (status)
    {
        const int millivolts = readWaterLevelMillivolts();
        if (millivolts < 0)
        {
            console.println("Water level signal unavailable. Check probe power, ground and signal wiring.");
            return false;
        }
        console.printf("Water level signal: %d mV\n", millivolts);
        if (s_calibrated)
            console.printf("Water level: %.1f%% (empty %u mV, full %u mV)\n", levelPercent(millivolts),
                           static_cast<unsigned>(s_calibration.emptyMv), static_cast<unsigned>(s_calibration.fullMv));
        else
            console.println("Water level needs calibration. Use wl empty, then wl full.");
        return false;
    }
    const int emptyMv = s_pendingEmptyMv;
    int millivolts = 0;
    const char *error = nullptr;
    if (!sensor_wl_capture_calibration(full, enabled, s_pendingEmptyMv, millivolts, error))
    {
        console.println(error);
        return false;
    }
    if (!full)
    {
        console.printf("Empty captured: %d mV. Fill the tank, then enter wl full.\n", millivolts);
        return false;
    }
    console.printf("Water level calibration saved (empty %d mV, full %d mV).\n", emptyMv, millivolts);
    return true;
}

bool sensor_wl_poll_calibration(Stream &console, bool enabled)
{
    static char line[16];
    static size_t length = 0;
    static bool discard = false;
    // Bound work per task pass and discard oversized commands as a whole.
    for (int count = 0; count < 32 && console.available(); ++count)
    {
        const int ch = console.read();
        if (ch < 0)
            break;
        if (ch == '\r' || ch == '\n')
        {
            const bool complete = length > 0 && !discard;
            line[length] = '\0';
            length = 0;
            discard = false;
            if (complete)
                return runCalibrationCommand(console, line, enabled);
        }
        else if (ch >= ' ' && ch <= '~' && length < sizeof(line) - 1)
        {
            line[length++] = static_cast<char>(ch);
        }
        else
        {
            discard = true;
        }
    }
    return false;
}
