#ifndef TASK_NETWORK_INTERNAL_H
#define TASK_NETWORK_INTERNAL_H

// ----------------------------------------------------------------------------
// task_network_internal.h — private glue between the 5 files task_network.cpp
// used to be a single 1000+-line file. NOT a public header: nothing outside
// src/core/ includes this (compare task_network.h, which IS the public
// surface — initNetworkTask()/networkTaskLoop()/broadcast*()/wsBroadcastLog()).
//
// The split, and which file owns what:
//   task_network.cpp     — task lifecycle (initNetworkTask/networkTaskLoop)
//                           + broadcastVitals()/broadcastConfig()/broadcastData()
//   auth.cpp              — single-owner login: s_authedClients tracking,
//                           sendAuthStatus(), handleAuthCommand(),
//                           handleLogoutCommand(), handleChangePasswordCommand()
//   firebase.cpp           — Firestore token exchange + firebaseUploadCycle()
//   websocket.cpp          — wsTextAllAuthed(), onWsEvent(),
//                           handleWebSocketMessage() (the top-level frame
//                           parser/router)
//   command_handlers.cpp   — sendCmdAck(), pin validation helpers, and
//                           handleDeviceCommand() (every command branch that
//                           isn't "auth"/"change_password": save_wifi,
//                           save_firebase, save_pins, calibrate_ph,
//                           calibrate_tds, save_features,
//                           save_sensor_enabled, save_intervals, test_firebase,
//                           reset_sensor_pin, factory_reset, reboot,
//                           request_vitals)
//
// Purely a structural split — no functionality changed from the original
// single-file implementation.
// ----------------------------------------------------------------------------
#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>

// ---------- websocket.cpp ----------
// Sends `payload` only to clients that have completed the auth handshake.
// Every broadcast*() in task_network.cpp, and webLog()'s WS frame (via
// wsBroadcastLog() in task_network.h), goes through this one choke point.
void wsTextAllAuthed(const String &payload);
// AsyncWebSocket's connect/disconnect/data event callback, registered on
// `ws` in initNetworkTask().
void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len);
// Parses one WS_EVT_DATA frame as JSON and routes it: "auth" -> auth.cpp,
// "change_password" -> auth.cpp, everything else (once authenticated) ->
// command_handlers.cpp's handleDeviceCommand().
void handleWebSocketMessage(AsyncWebSocketClient *client, void *arg, uint8_t *data, size_t len);

// ---------- auth.cpp ----------
// Single-owner WS login gatekeeper. See auth.cpp for the full contract.
bool wsClientIsAuthed(uint32_t clientId);
void wsMarkClientAuthed(uint32_t clientId);
void wsForgetClient(uint32_t clientId); // called from websocket.cpp's WS_EVT_DISCONNECT
void sendAuthStatus(AsyncWebSocketClient *client);
void broadcastAuthStatus(uint32_t skipClientId = 0);
void auth_reset_session_and_lockout();
void handleAuthCommand(AsyncWebSocketClient *client, JsonDocument &doc);
void handleLogoutCommand(AsyncWebSocketClient *client, JsonDocument &doc);
void handleChangePasswordCommand(AsyncWebSocketClient *client, JsonDocument &doc);

// ---------- firebase.cpp ----------
// The network task only schedules; the dedicated worker owns TLS/uploads.
void firebaseStartWorker();
void firebaseRequestUpload();
void firebaseRequestSetupWork();
bool firebaseRequestTest(uint32_t clientId);
bool firebaseRequestPairing(uint32_t clientId, const char *action, const char *argument);
bool firebaseValidDeviceName(const char *name);
String firebaseSavedPassword();
String firebaseAutomaticEmail();
String firebaseLastUpdated();
void firebaseNetworkLoop(); // deliver completed manual-test acknowledgement
void firebaseSetEnabled(bool enabled);
struct FirebaseStatus
{
    bool ready;
    uint32_t lastOkMs;
    char lastError[64];
};
FirebaseStatus firebaseReadStatus();
// One Firestore commit with the latest completed sensor snapshot, worker only.
void firebaseUploadCycle();
// Save credentials atomically with respect to worker/test configuration copies.
void firebaseApplySettings(const char *api, const char *project, const char *email,
                           const char *password, const char *collection);
// Clears the cached Identity Toolkit ID token so the next upload cycle signs
// in fresh. Call this any time fb_email/fb_pass/fb_project/fb_api_key change
// — see save_firebase in command_handlers.cpp.
void firebaseInvalidateToken();
// On-demand connectivity check for the Settings > Cloud Provisioning "Test
// Connection" button (test_firebase command, command_handlers.cpp). Signs in
// fresh (never reuses firebaseUploadCycle()'s cached token) and does a real
// Firestore GET against the configured project. Returns true/false; on
// false, errorOut is filled with a human-readable reason.
bool firebaseTestConnection(String &errorOut);
// Resets the consecutive-upload-failure counter that can auto-disable
// currentConfig.firebase_enabled (see FIREBASE_MAX_CONSECUTIVE_FAILURES in
// firebase.cpp). Call whenever the user explicitly re-enables Firebase
// Upload (save_features, command_handlers.cpp) — an explicit "try again"
// deserves a fresh set of attempts, not an immediate re-disable.
void firebaseResetFailureCount();

// ---------- command_handlers.cpp ----------
// Sends a per-command acknowledgement directly to the requesting client only
// (never broadcast) — see the definition in command_handlers.cpp for the
// full contract the frontend's sendCommand()/handleCommandResult() (app.js)
// depends on.
void sendCmdAck(AsyncWebSocketClient *client, const String &cmd, bool ok, const String &error = "", bool rebootRequired = false);
// Every command other than "auth"/"change_password" — save_wifi,
// save_firebase, save_pins, calibrate_ph, calibrate_tds, save_features,
// save_sensor_enabled, save_intervals, reset_sensor_pin, test_firebase, factory_reset,
// reboot, request_vitals. Only ever called once the client has passed auth
// (see the gate in handleWebSocketMessage(), websocket.cpp).
void handleDeviceCommand(AsyncWebSocketClient *client, const String &cmd, JsonDocument &doc);

#endif // TASK_NETWORK_INTERNAL_H
