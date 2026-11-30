// ----------------------------------------------------------------------------
// task_network.cpp — network task lifecycle + telemetry broadcast.
// ----------------------------------------------------------------------------
// This file used to be 1000+ lines and contained EVERYTHING network-related:
// auth, Firebase upload, the WebSocket event/command dispatcher, and every
// individual command handler. It's now split into (see
// task_network_internal.h for the full map):
//   task_network.cpp     — this file: task lifecycle + broadcast*() senders
//   auth.cpp              — single-owner login
//   firebase.cpp           — Firestore token exchange + upload cycle
//   websocket.cpp          — AsyncWebSocket event/message dispatcher
//   command_handlers.cpp   — every "command" branch + pin validation
// Purely a structural split — no functionality changed.
// ----------------------------------------------------------------------------
#include "task_network.h"
#include "task_network_internal.h"
#include "state.h"
#include "telemetry.h"
#include "local_network.h"
#include "device_pairing.h"
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

unsigned long lastVitalsTime = 0;
unsigned long lastDataTime = 0;
unsigned long lastFirebaseTime = 0;

// Public entry point declared in task_network.h — see the comment there for
// why this thin wrapper exists instead of exposing wsTextAllAuthed() (defined
// in websocket.cpp) directly.
void wsBroadcastLog(const String &payload)
{
    wsTextAllAuthed(payload);
}

void initNetworkTask()
{
    printBootSection("NETWORK");
    telemetryInit();

    pairingInit(server);

    // Register the concrete JSON route before the catch-all static handler.
    localNetworkInit(server);

    // 2. Web Server & File System
    // NOTE: LittleFS is already mounted once in state_init() (see src/core/state.cpp),
    // and a bad mount there now halts boot before this task ever runs. Calling
    // LittleFS.begin() again here was redundant — it just re-returned true on an
    // already-mounted filesystem. We reuse the vitals flag set by state_init() instead.
    if (!currentVitals.littlefs_ok)
    {
        webLog(0, LOG_ERR, "LittleFS Mount Failed!");
    }
    else
    {
        server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html").setFilter([](AsyncWebServerRequest *request) {
            const String &path = request->url();
            if (path.indexOf("..") >= 0 || path.indexOf('%') >= 0) return false;
            return path == "/" || path == "/index.html" || path == "/manifest.json" ||
                path.startsWith("/css/") || path.startsWith("/js/") || path.startsWith("/icons/") ||
                path.startsWith("/fonts/");
        });
    }

    // 3. Web Server & File System Setup Complete
    // (Native OTA Mount removed for attack surface reduction)

    // 4. WebSocket Mount
    ws.onEvent(onWsEvent);
    server.addHandler(&ws);

    // 5. Start Server
    server.begin();
    firebaseStartWorker();
}

void networkTaskLoop()
{
    ws.cleanupClients();
    pairingNetworkLoop();
    localNetworkLoop();
    firebaseNetworkLoop();

    unsigned long currentMillis = millis();
    static IPAddress lastAddress;
    const auto address = WiFi.status() == WL_CONNECTED ? WiFi.localIP() : IPAddress{};
    if (address != lastAddress)
    {
        if (address != IPAddress()) webLog(0, LOG_INFO, "Web Server ready at: http://" + address.toString() + ":80/");
        lastAddress = address;
    }

    // Dynamic cadence for Vitals (was a hardcoded 1000ms literal — now backed
    // by currentConfig.interval_vitals_ms, same pattern as the other timers).
    if (currentMillis - lastVitalsTime >= currentConfig.interval_vitals_ms)
    {
        lastVitalsTime = currentMillis;
        broadcastVitals();
    }

    // Dynamic cadence for Data Push based on configuration
    if (currentMillis - lastDataTime >= currentConfig.interval_ws_ms)
    {
        lastDataTime = currentMillis;
        broadcastData();
    }

    // Schedule one latest-state upload. TLS/HTTP runs on its own worker so
    // slow internet cannot stop local dashboard pushes or socket upkeep.
    if (currentMillis - lastFirebaseTime >= currentConfig.interval_fb_ms)
    {
        lastFirebaseTime = currentMillis;
        firebaseRequestUpload();
    }
}

// (configureOtaRoutes removed)

void broadcastVitals()
{
    if (ws.count() == 0)
        return;

    JsonDocument doc;
    doc["type"] = "vitals";
    doc["rssi"] = WiFi.RSSI();
    doc["free_heap"] = ESP.getFreeHeap();
    doc["min_free_heap"] = ESP.getMinFreeHeap();
    doc["uptime"] = millis() / 1000;
    doc["wifi_status"] = pairingNetworkStatus();

    // firebase_ready now reflects the outcome of the most recent real upload
    // attempt (see firebaseUploadCycle()), not just "Wi-Fi up + key present" —
    // that old proxy reported "ready" even though no upload had ever been
    // attempted. If the feature is off, report false rather than a stale
    // last-known state.
    const auto firebase = firebaseReadStatus();
    doc["firebase_ready"] = pairingEnabled() ? pairingCloudReady() : firebase.ready;
    doc["firebase_last_ok_ms"] = pairingEnabled() ? pairingCloudLastOk() : firebase.lastOkMs;
    doc["firebase_last_error"] = firebase.lastError;

    String payload;
    serializeJson(doc, payload);
    wsTextAllAuthed(payload);
}

void broadcastConfig()
{
    if (ws.count() == 0)
        return;

    JsonDocument doc;
    doc["type"] = "config";
    doc["wifi_ssid"] = currentConfig.wifi_ssid;
    doc["fb_api"] = currentConfig.fb_api_key;
    doc["fb_proj"] = currentConfig.fb_project;
    doc["fb_email"] = currentConfig.fb_email;
    if (!pairingEnabled()) doc["fb_auto_email"] = firebaseAutomaticEmail();
    doc["app_provisioned"] = pairingEnabled();
    doc["fb_col"] = currentConfig.fb_collection;
    doc["dev_id"] = pairingDeviceId();
    doc["ph_off"] = currentConfig.ph_offset;
    doc["ph_slope"] = currentConfig.ph_slope;
    doc["tds_k"] = currentConfig.tds_k;

    // Saved passwords stay out of configuration broadcasts. Admins can
    // request a specific password with the reveal control.

    // Feature flags — no reboot required for either of these.
    doc["demo"] = currentConfig.demo_mode;
    doc["fb_en"] = currentConfig.firebase_enabled;

    // Timing intervals (Part 5.8) — all three are already fully wired into
    // the firmware; this just exposes them for a "Timing" Settings card.
    doc["int_read"] = currentConfig.interval_read_ms;
    doc["int_ws"] = currentConfig.interval_ws_ms;
    doc["int_vit"] = currentConfig.interval_vitals_ms;
    doc["int_fb"] = currentConfig.interval_fb_ms;

    // Per-sensor enabled state. Order matches the SensorID enum in config.h
    // (S_WL, S_LIGHT, S_TDS, S_DHT, S_PH, S_WTEMP) — NOT the pin-array order
    // used by doc["pins"] below, which is ordered differently for historical
    // reasons. Keep these two arrays' orderings distinct and intentional.
    JsonArray sEn = doc["s_en"].to<JsonArray>();
    for (int i = 0; i < S_COUNT; i++)
        sEn.add(currentConfig.sensor_enabled[i]);

    // Send pins to JS UI for settings rendering
    // Order MUST match JS parser: TDS, DHT, pH, WaterTemp, WaterLevel, SDA, SCL, WaterLevelPower
    JsonArray pins = doc["pins"].to<JsonArray>();
    pins.add(currentConfig.pin_tds);
    pins.add(currentConfig.pin_dht);
    pins.add(currentConfig.pin_ph);
    pins.add(currentConfig.pin_ds18b20);
    pins.add(currentConfig.pin_wl);
    pins.add(currentConfig.pin_lux_sda);
    pins.add(currentConfig.pin_lux_scl);
    pins.add(currentConfig.pin_wl_power);

    String payload;
    serializeJson(doc, payload);
    wsTextAllAuthed(payload);
}

void broadcastData()
{
    if (ws.count() == 0)
        return;

    JsonDocument doc;
    const auto snapshot = telemetryRead();
    writeDashboardTelemetry(doc.to<JsonObject>(), snapshot, telemetryUptimeMs());

    String payload;
    serializeJson(doc, payload);
    wsTextAllAuthed(payload);
}
