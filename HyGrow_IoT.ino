#include <Arduino.h>
#include <esp_system.h>
#include "src/core/state.h"
#include "src/core/task_network.h"
#include "src/core/device_pairing.h"
#include "src/core/task_sensor.h"
#include "src/core/pin_safety.h"
#include "src/utils/led_status.h"

// Human-readable label for esp_reset_reason(), so a crash/watchdog reboot
// is obvious in the serial log instead of just showing up as a silent
// USB CDC disconnect/reconnect.
static const char *resetReasonToString(esp_reset_reason_t reason)
{
    switch (reason)
    {
    case ESP_RST_POWERON:
        return "POWERON (normal power-up)";
    case ESP_RST_EXT:
        return "EXT (external pin reset)";
    case ESP_RST_SW:
        return "SW (esp_restart() / software reset)";
    case ESP_RST_PANIC:
        return "PANIC (exception / crash)";
    case ESP_RST_INT_WDT:
        return "INT_WDT (interrupt watchdog timeout)";
    case ESP_RST_TASK_WDT:
        return "TASK_WDT (task watchdog timeout — likely a blocked/hung task)";
    case ESP_RST_WDT:
        return "WDT (other watchdog timeout)";
    case ESP_RST_DEEPSLEEP:
        return "DEEPSLEEP (woke from deep sleep)";
    case ESP_RST_BROWNOUT:
        return "BROWNOUT (voltage dropped too low)";
    case ESP_RST_SDIO:
        return "SDIO reset";
    default:
        return "UNKNOWN";
    }
}

// Old firmware or manually edited NVS may contain a pin the current board
// cannot use. Neutralize it before any sensor driver touches the GPIO.
//
// This disables the affected sensor via sensor_enabled[] — the single on/off
// switch in this firmware — rather than altering the pin number itself, so
// the offending GPIO stays visible in the UI for the user to correct.
static void enforceForbiddenPins()
{
    struct PinRef
    {
        int *pin;
        SensorID sensor;
        const char *name;
        bool analogInput;
    };
    PinRef pins[] = {
        {&currentConfig.pin_dht, S_DHT, "DHT22", false},
        {&currentConfig.pin_ds18b20, S_WTEMP, "DS18B20", false},
        {&currentConfig.pin_tds, S_TDS, "TDS", true},
        {&currentConfig.pin_ph, S_PH, "pH", true},
        {&currentConfig.pin_lux_sda, S_LIGHT, "BH1750 SDA", false},
        {&currentConfig.pin_lux_scl, S_LIGHT, "BH1750 SCL", false},
        {&currentConfig.pin_wl, S_WL, "Water Level Signal", true},
        {&currentConfig.pin_wl_power, S_WL, "Water Level Power", false},
    };

    bool changed = false;
    for (auto &p : pins)
    {
        if (!sensorPinIsUsable(*p.pin, p.analogInput))
        {
            webLog(0, LOG_WARN, "FORBIDDEN PIN: " + String(p.name) + " was configured on GPIO" +
                            String(*p.pin) + ". Disabling this sensor to protect the board. "
                            "Assign a different pin in Settings, then re-enable it.");
            currentConfig.sensor_enabled[p.sensor] = false;
            changed = true;
        }
    }

    if (changed)
    {
        state_save();
    }
}

// ----------------------------------------------------------------------------
// BOOT is sampled only during normal operation. Defer the actual reboot
// until it is released so GPIO0 cannot select the ROM download loader.
constexpr uint8_t BOOT_BUTTON_PIN = 0;
constexpr unsigned long BOOT_POLL_MS = 50;
constexpr unsigned long BOOT_HOLD_PAIR_MS = 3000;
constexpr unsigned long BOOT_HOLD_OWNER_RESET_MS = 30000;

void bootButtonTaskWrapper(void *)
{
    pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
    bool pressed = false;
    bool resetArmed = false;
    unsigned long pressStart = 0;
    unsigned long releaseStart = 0;
    for (;;)
    {
        const auto now = millis();
        if (digitalRead(BOOT_BUTTON_PIN) == LOW)
        {
            releaseStart = 0;
            if (!pressed)
            {
                pressed = true;
                pressStart = now;
            }
            if (!resetArmed && now - pressStart >= BOOT_HOLD_OWNER_RESET_MS)
            {
                resetArmed = true;
                ledBlink(255, 0, 0, 3);
            }
        }
        else if (pressed)
        {
            if (!releaseStart) releaseStart = now;
            if (now - releaseStart >= 100)
            {
                if (resetArmed || releaseStart - pressStart >= BOOT_HOLD_OWNER_RESET_MS) pairingRequestReset();
                else if (releaseStart - pressStart >= BOOT_HOLD_PAIR_MS) pairingRequestWindow();
                pressed = resetArmed = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(BOOT_POLL_MS));
    }
}

// Task handles
TaskHandle_t NetworkTaskHandle;
TaskHandle_t SensorTaskHandle;
TaskHandle_t BootButtonTaskHandle;

// Set true once initNetworkTask() has finished bringing up Wi-Fi/AP and the
// web server. The sensor task waits on this before it starts touching any
// hardware, so a slow/failing Wi-Fi connect (up to the 15s STA timeout,
// longer if it falls back to SoftAP) no longer races sensor init against
// network bring-up.
static volatile bool networkReady = false;

// Task wrappers for FreeRTOS
void networkTaskWrapper(void *parameter)
{
    initNetworkTask();
    networkReady = true;
    for (;;)
    {
        networkTaskLoop();
        vTaskDelay(10 / portTICK_PERIOD_MS); // Yield to IDLE task
    }
}

void sensorTaskWrapper(void *parameter)
{
    while (!networkReady)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    initSensorTask();
    for (;;)
    {
        sensorTaskLoop();
        vTaskDelay(10 / portTICK_PERIOD_MS); // Yield to IDLE task
    }
}

void setup()
{
    Serial.begin(115200);
    delay(1000); // Give serial monitor time to connect

    printBootSection("SYSTEM");
    Serial.println(F("HyGrow IoT — booting..."));

    // PSRAM check — printed unconditionally, every boot. This is the ONLY
    // reliable way to confirm PSRAM is actually enabled: the "PLATFORM:"
    // and "HARDWARE:" lines PlatformIO prints during compilation come from
    // the esp32-s3-devkitc-1 board JSON's static metadata (that board
    // profile is the N8/no-PSRAM variant — platform-espressif32 has no
    // dedicated N16R8 profile) and never reflect the board_build.arduino.
    // memory_type / -DBOARD_HAS_PSRAM overrides in platformio.ini, so they
    // will keep printing "No PSRAM" at compile time even when PSRAM is
    // correctly enabled and working. psramFound() asks the chip directly,
    // at runtime, after boot — this is ground truth.
    if (psramFound())
    {
        Serial.printf("PSRAM:        OK (%u bytes detected)\n", ESP.getPsramSize());
    }
    else
    {
        Serial.println(F("PSRAM:        NOT DETECTED — check board_build.arduino.memory_type in platformio.ini"));
    }

    // Log WHY we rebooted. If this ever prints TASK_WDT or PANIC, the
    // previous boot crashed/hung — it did not just lose its USB connection.
    esp_reset_reason_t reason = esp_reset_reason();
    Serial.print(F("Reset reason: "));
    Serial.println(resetReasonToString(reason));

    printBootSection("STORAGE & CONFIG");

    // 1. Initialize NVS and load all variables into currentConfig
    state_init();

    // 1a''. Surface WHY the device restarted, in a way that survives past
    // this boot's Serial session. state_init() (just above) already loaded
    // the PREVIOUS boot's reason from its own NVS namespace before this
    // call overwrites it with the current one — so a browser that opens
    // the web Terminal well after a crash still sees, via the log ring
    // buffer, that (e.g.) "the board came back up because of a PANIC",
    // not just silence. webLog() itself already goes to Serial too, so
    // this doesn't duplicate the resetReasonToString() print below; it's
    // the boot BEFORE this one that's being reported here.
    {
        String lastReason = state_get_last_reset_reason();
        if (lastReason.length() > 0)
        {
            webLog(0, LOG_INFO, "Previous startup cause: " + lastReason);
        }
        webLog(0, (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT || reason == ESP_RST_BROWNOUT) ? LOG_WARN : LOG_INFO,
               "Current restart cause: " + String(resetReasonToString(reason)));
        state_log_reset_reason(resetReasonToString(reason));
    }

    printBootSection("AUTH");

    // 1a'. Mount the single-owner auth namespace and load the admin
    // password/session token into RAM. Deliberately separate from
    // state_init() above — see the long comment on the auth_*() decls in
    // state.h for why auth has its own NVS namespace and lifecycle. Must run
    // before the network task starts, since the WS gatekeeper
    // (handleAuthCommand() in auth.cpp) depends on it from the very
    // first client connection.
    auth_init();

    // Log setup state without disclosing credentials.
    webLog(0, LOG_INFO, auth_is_configured() ? "Admin password configured." : "Admin password setup required.");

    // 1a. LittleFS is mounted inside state_init(). A failed mount here means
    // the web UI (and everything served from it) is unavailable — continuing
    // to boot would silently start serving nothing, or a broken partial site.
    // Halt loudly instead so a bad/missing filesystem image is obvious.
    //
    // This halt happens BEFORE either FreeRTOS task is created (the
    // xTaskCreatePinnedToCore() calls are further down in setup()), and
    // state_factory_reset()/ESP.restart() are never reached from here either
    // — so with no filesystem, sensor init/reads and the network/web server
    // never start at all. Nothing "keeps checking sensors" once this branch
    // is taken; the board does nothing else but blink and wait to be
    // re-flashed or power-cycled.
    if (!currentVitals.littlefs_ok)
    {
        Serial.println("FATAL: LittleFS mount failed. The web UI cannot be served.");
        Serial.println("Sensor and network tasks will NOT be started — halting here.");
        Serial.println("Re-flash the filesystem image (Upload Filesystem Image) and reset the board.");
        ledStatusInit();
        // Distinct solid magenta — reserved exclusively for this failure
        // mode so it's never confused with a runtime sensor-error color or
        // the multi-sensor-failure white strobe. See ledFilesystemHaltSolid()
        // in led_status.cpp. Set once; the LED needs no further attention
        // since nothing else runs past this point.
        ledFilesystemHaltSolid();
        while (true)
        {
            delay(1000);
        }
    }

    // 1b. Neutralize invalid or reserved pins
    // before any sensor init code gets a chance to touch it.
    enforceForbiddenPins();

    // 1c. Bring up the status LED before either task starts, so it's
    // available the moment the sensor task begins reporting health.
    ledStatusInit();

    // 2. Pin Network Task to Core 0 (Handles Wi-Fi, the web server, WebSockets, LittleFS)
    // Periodic cloud requests run on a separate notification-driven worker;
    // keep the existing stack headroom for config/NVS and JSON operations.
    xTaskCreatePinnedToCore(
        networkTaskWrapper,
        "NetworkTask",
        10240,
        NULL,
        1,
        &NetworkTaskHandle,
        0);

    // 3. Pin Sensor Task to Core 1 (Handles analog reads, DHT, I2C)
    xTaskCreatePinnedToCore(
        sensorTaskWrapper,
        "SensorTask",
        4096,
        NULL,
        1,
        &SensorTaskHandle,
        1);

    // 4. BOOT button hold-to-reset watcher, pinned to Core 0 alongside the
    // network task. Tiny stack — it only does digitalRead()/millis() polling
    // and, on a long hold, calls into state.cpp/led_status.cpp.
    xTaskCreatePinnedToCore(
        bootButtonTaskWrapper,
        "BootButtonTask",
        2048,
        NULL,
        1,
        &BootButtonTaskHandle,
        0);
}

void loop()
{
    // FreeRTOS handles the tasks. We can just suspend the main loop task to save resources.
    vTaskDelete(NULL);
}
