"""Exercise the firmware session dispatcher with fixture keys and a mock radio."""
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = (ROOT / "src/core/device_pairing.cpp").read_text(encoding="utf-8")
TELEMETRY = (ROOT / "src/core/telemetry_json.cpp").read_text(encoding="utf-8")


def fragment(start, stop):
    left = SOURCE.index(start)
    return SOURCE[left:SOURCE.index(stop, left)]


FIXTURE = r'''
#include "pairing_wifi.h"
#include "pairing_session.h"
#include <atomic>
#include <string>
#include <cassert>
#include <cmath>
#include <limits>
#include <iostream>
using String = std::string;
constexpr uint32_t recordMagic = 123;
''' + fragment("struct Credentials", "struct CloudAccessToken") + fragment("enum class JoinState", "uint32_t s_scanStarted") + r'''
constexpr uint32_t windowMarker = 1u << 31;
constexpr size_t doctorPasswordMax = 64;
constexpr char s_deviceId[] = "fixture";
String s_challenge(32, 'c');
uint8_t s_bootstrap[32]{};
bool s_resetRequested = false, s_recoveringWifi = false, s_storageReady = false;
bool s_openedRecovery = false, s_restoringClaim = false;
uint32_t s_windowStart = windowMarker, s_connectStarted = 0, s_disconnectReason = 0;
uint64_t s_expiresAt = 0;
Credentials s_current, s_candidate;
JoinState s_state = JoinState::Idle;
struct Lock { Lock() {} };
struct { void remove(const char *) {} } s_storage;
constexpr int WL_CONNECTED = 3;
String connected;
struct {
    int link = 0, disconnects = 0, attempts = 0;
    bool autoReconnect = true, address = true;
    int status() { return link; }
    String SSID() { return connected; }
    bool localIP() { return address; }
    void disconnect(bool, bool) { ++disconnects; } // delayed status change, like the station event
    void begin(const char *ssid, const char *) { ++attempts; connected = ssid; }
    void setAutoReconnect(bool enabled) { autoReconnect = enabled; }
} WiFi;
void connect(const Credentials &record) { connected = record.ssid; }
uint32_t clockMs = 1000;
uint32_t millis() { return clockMs; }
uint64_t epochMs() { return 0; }
bool pairingWindowOpen() { return s_windowStart != 0; }
void openWindow() { s_windowStart = windowMarker; }
void closeWindow(bool) { s_windowStart = 0; s_session = Session{}; }
void stopScan() { s_scan = ScanState::Idle; }
void startScan() { s_scan = ScanState::Running; }
void ledBlink(int,int,int,int,int,int) {}
enum class PairingLedStatus { Verified, Retry, Joining, Paired };
void ledSetPairingStatus(PairingLedStatus) {}
enum SensorID { S_DHT, S_WTEMP, S_TDS, S_LIGHT, S_PH, S_WL };
struct TelemetrySnapshot {
    uint32_t sampleSequence = 1, readIntervalMs = 2000;
    uint64_t sampledUptimeMs = 3000;
    bool simulated[6]{};
    bool enabled[6] = {true, true, true, true, true, false};
    struct {
        float temp_c = 23.456, humidity = 66.5, water_temp_c = 20, tds_ppm = 980, lux = 82000;
        float ph_val = NAN, wl_percent = 100, vpd_kpa = 1.2;
        bool tds_comp_using_fake_water_temp = false;
        uint32_t last_ok_ms[6] = {1, 1, 1, 1, 1, 1};
        char last_err[6][2]{};
    } sensors;
};
TelemetrySnapshot sample;
uint64_t uptime = 3800;
TelemetrySnapshot telemetryRead() { return sample; }
uint64_t telemetryUptimeMs() { return uptime; }
''' + TELEMETRY[TELEMETRY.index("uint8_t telemetrySensorStatus"):TELEMETRY.index("static void reading")] + r'''
bool auth_check_password(const String &value) { return value == "fixture"; }
''' + fragment("enum class WifiAttempt", "String newChallenge") + fragment("enum class DeviceAccess", "void status(") + r'''
bool auth_store_password(const String &) { return true; }
void auth_reset_session_and_lockout() {}
void refreshChallenge() {}
namespace pairingCrypto {
// Only exercise the state machine here. The fixture passes clear JSON
// after a mock successful authentication, and rejects a missing key.
bool decrypt(const uint8_t *key, JsonObjectConst value, size_t, JsonDocument &plain) {
    if (!key[0] || value.isNull()) return false;
    plain.set(value);
    return true;
}
bool decode(const char *encoded, size_t size, uint8_t *key) {
    if (String(encoded) != "test-key") return false;
    memset(key, 1, size);
    return true;
}
String sign(const uint8_t *, const String &) { return ""; }
bool verify(const uint8_t *, const String &, const char *) { return false; }
}
JsonDocument response;
void status(const char *state, const char *code = nullptr) {
    response.clear();
    response["state"] = state;
    if (code) response["code"] = code;
}
void sendSession(JsonDocument &doc) {
    assert(measureJson(doc) <= pairingSession::maxPayload);
    JsonDocument envelope;
    envelope["iv"] = String(24, '0');
    envelope["ciphertext"] = String(measureJson(doc) * 2, 'a');
    envelope["tag"] = String(32, '0');
    assert(measureJson(envelope) <= 512);
    response.set(doc);
}
''' + fragment("bool validId(", "uint64_t epochMs()") + fragment("void sessionHeader(", "int post(") + r'''
void request(const String &fields, uint32_t seq = 0, String challenge = s_challenge) {
    const String action = seq ? "session" : "verify";
    processFrame("{\"action\":\"" + action + "\",\"wifi\":{\"action\":\"" + action +
                 "\",\"seq\":" + std::to_string(seq) + ",\"challenge\":\"" + challenge + "\"," + fields + "}}");
}

int main() {
    request(R"("command":"rescan")", 1);
    assert(response["state"] == "error" && s_scan == ScanState::Idle);
    request(R"("ownershipEpoch":0,"adminPassword":"fixture")");
    assert(response["code"] == "invalid_claim");
    s_current.ownershipEpoch = 4;
    strcpy(s_current.ssid, "old-network");
    s_current.lanKey[0] = 1;
    request(R"("ownershipEpoch":3,"adminPassword":"fixture")");
    assert(response["code"] == "invalid_claim");
    clockMs = UINT32_MAX - 1000;
    for (int i = 0; i < 4; ++i) {
        request(R"("ownershipEpoch":4,"adminPassword":"wrong")");
        assert(response["code"] == "admin_password" && !s_session.active());
    }
    request(R"("ownershipEpoch":4,"adminPassword":"wrong")");
    assert(response["code"] == "access_cooldown" && !s_session.active());
    clockMs += 29999;
    request(R"("ownershipEpoch":4,"adminPassword":"fixture")");
    assert(response["code"] == "access_cooldown" && !s_session.active());
    assert(accessHttpStatus(checkAccess("fixture")) == 429);
    ++clockMs;
    assert(accessHttpStatus(checkAccess("fixture")) == 200);
    assert(accessHttpStatus(checkAccess("wrong")) == 403);
    request(R"("ownershipEpoch":4,"adminPassword":"fixture")");
    assert(response["state"] == "verified" && response["seq"] == 0 && response["challenge"] == s_challenge);
    request(R"("command":"rescan")", 1);
    assert(response["scanning"] == true);
    request(R"("command":"stop")", 1);
    assert(pairingWindowOpen() && response["state"] == "error");
    request(R"("command":"stop")", 2, "another-session");
    assert(pairingWindowOpen() && response["state"] == "error");
    s_scan = ScanState::Ready;
    using pairingSession::addNetwork;
    addNetwork(s_scanResults, "", -12, false);
    addNetwork(s_scanResults, "\xc0\x80", -12, false);
    addNetwork(s_scanResults, "test-network", -78, true);
    addNetwork(s_scanResults, "test-network", -42, true);
    addNetwork(s_scanResults, "test-network", -24, false);
    assert(s_scanResults.size() == 1 && s_scanResults[0].rssi == -42 && s_scanResults[0].secure);
    addNetwork(s_scanResults, String(32, '"').c_str(), -100, false);
    addNetwork(s_scanResults, u8"घर", -90, true);
    for (int i = 0; i < 40; ++i)
        addNetwork(s_scanResults, (String(30, 'a') + std::to_string(i)).c_str(), -75, false);
    size_t offset = 0;
    uint32_t seq = 1;
    do {
        request(R"("command":"networks","offset":)" + std::to_string(offset), ++seq);
        assert(response["networks"].size() > 0 && response["seq"] == seq);
        offset += response["networks"].size();
        if (!response["next"].isNull()) assert(response["next"] == offset);
    } while (!response["next"].isNull());
    assert(offset == s_scanResults.size());
    // Choosing the existing SSID and password through scan or saved Wi-Fi
    // must keep the working station link, including on stop.
    strcpy(s_current.password, "old-password");
    WiFi.link = WL_CONNECTED;
    connected = s_current.ssid;
    request(R"("command":"join","ssid":"old-network","password":"old-password")", ++seq);
    assert(response["state"] == "joining" && wifiAttemptReady(s_candidate));
    assert(WiFi.attempts == 0 && WiFi.disconnects == 0 && failClaim(nullptr));
    request(R"("command":"join","useSavedWifi":true)", ++seq);
    assert(wifiAttemptReady(s_candidate) && !WiFi.attempts && !WiFi.disconnects && failClaim(nullptr));

    // A different password on that same network must never inherit the
    // previous IP address, even if the old status persists for seconds.
    request(R"("command":"join","ssid":"old-network","password":"new-password")", ++seq);
    assert(!wifiAttemptReady(s_candidate) && !WiFi.autoReconnect && WiFi.disconnects == 1 && !WiFi.attempts);
    clockMs += 1000;
    ++s_ipEvents; // delayed IP callback from the previous station
    assert(!wifiAttemptReady(s_candidate));
    WiFi.link = 0;
    assert(!wifiAttemptReady(s_candidate) && WiFi.autoReconnect && WiFi.attempts == 1);
    WiFi.link = WL_CONNECTED;
    assert(!wifiAttemptReady(s_candidate));
    ++s_ipEvents;
    WiFi.address = false;
    assert(!wifiAttemptReady(s_candidate));
    WiFi.address = true;
    connected = "different-network";
    assert(!wifiAttemptReady(s_candidate));
    connected = "old-network";
    assert(wifiAttemptReady(s_candidate) && !strcmp(s_current.password, "old-password"));
    assert(failClaim(nullptr));
    WiFi.link = 0;
    std::cout << "Access cooldown, identical-network reuse and fresh IP after switching credentials passed.\n";
    request(R"("command":"join","ssid":"new-network","password":"bad")", ++seq);
    assert(response["code"] == "invalid_wifi" && s_state == JoinState::Idle);
    request(R"("command":"join","ssid":"new-network","password":"incorrect")", ++seq);
    assert(connected == "new-network" && response["state"] == "joining" && s_recoveringWifi);
    request(R"("command":"status")", ++seq);
    assert(response["state"] == "joining" && response["age"] == 800 && response["v"].size() == 8);
    assert(response["m"] == true && response["w"] == false && response["i"] == 2000 && response["s"] == 1);
    assert(response["v"][5].isNull() && response["v"][6].isNull() && response["v"][4] == 82000);
    assert(failClaim("wifi_auth") && connected == "old-network");
    request(R"("command":"status")", ++seq);
    assert(response["state"] == "error" && response["code"] == "wifi_auth" && response["v"].size() == 8);
    request(R"("command":"identify")", ++seq);
    assert(response["state"] == "verified");
    request(R"("command":"join","ssid":"new-network","password":"corrected")", ++seq);
    assert(response["state"] == "joining" && connected == "new-network");
    assert(s_candidate.ownershipEpoch == 4 && s_candidate.lanKey[0] == 1);
    request(R"("command":"stop")", ++seq);
    assert(response["state"] == "stopped" && !pairingWindowOpen() && !s_session.active() && s_openedRecovery);
    assert(connected == "old-network" && s_state == JoinState::Idle);

    openWindow();
    s_current = Credentials{};
    s_bootstrap[0] = 1;
    processFrame(R"({"action":"verify","sealed":{"deviceId":"fixture","challenge":"cccccccccccccccccccccccccccccccc",
        "resetCounter":0,"ownershipEpoch":1,"expiresAt":10000,"ownerUid":"account","claimId":"attempt",
        "pairingKey":"test-key","lanKey":"test-key"},"wifi":{"challenge":"cccccccccccccccccccccccccccccccc",
        "ownershipEpoch":0,"action":"verify","adminPassword":"fixture"}})");
    assert(response["state"] == "verified" && !s_current.ownershipEpoch);
    request(R"("command":"join","ssid":"no-internet","password":"test-pass")", 1);
    assert(!s_recoveringWifi && s_state == JoinState::Joining && !s_current.ownershipEpoch);
    s_state = JoinState::Pending;
    request(R"("command":"status")", 2);
    assert(response["state"] == "pending" && response["v"].size() == 8);
    assert(failClaim("cloud_unavailable"));
    request(R"("command":"status")", 3);
    assert(response["code"] == "cloud_unavailable" && response["v"].size() == 8);
    assert(response["m"] == true && response["w"] == false);
    request(R"("command":"join","ssid":"online","password":"test-pass")", 4);
    assert(!s_current.ownershipEpoch && s_candidate.ownershipEpoch == 1 && connected == "online");
    s_state = JoinState::Completing;
    request(R"("command":"stop")", 5);
    assert(response["code"] == "busy" && s_session.active());
    finishPairing();
    assert(response["state"] == "paired" && response["seq"] == 5 && !pairingWindowOpen() && !s_session.active());

    // Dashboard polls report actual station state independently of internet
    // access, and do not close an active owner session on Wi-Fi recovery.
    openWindow();
    s_state = JoinState::Idle;
    s_current.ownershipEpoch = 4;
    s_current.lanKey[0] = 1;
    request(R"("ownershipEpoch":4,"adminPassword":"fixture")");
    sample.sampleSequence = 0;
    request(R"("command":"status")", 1);
    assert(response["s"] == 0 && response["age"].isNull() && response["i"] == 2000 && response["m"] == true);
    for (JsonVariantConst value : response["v"].as<JsonArrayConst>()) assert(value.isNull());
    sample.sampleSequence = 15;
    sample.readIntervalMs = 60000;
    sample.simulated[S_DHT] = true;
    sample.sensors.last_err[S_WTEMP][0] = 'x';
    sample.sensors.tds_comp_using_fake_water_temp = true;
    sample.sensors.lux = 0;
    sample.sensors.ph_val = 7.1f;
    sample.sensors.last_ok_ms[S_PH] = 0;
    WiFi.link = WL_CONNECTED;
    request(R"("command":"status")", 2);
    assert(response["w"] == true && response["s"] == 15 && response["i"] == 60000 && response["age"] == 800);
    for (size_t index : {0, 1, 2, 3, 5, 6, 7}) assert(response["v"][index].isNull());
    assert(response["v"][4] == 0 && s_session.active() && pairingWindowOpen());
    WiFi.link = 0;
    sample = TelemetrySnapshot{};
    sample.enabled[S_WL] = true;
    sample.sensors.ph_val = 6.28f;
    sample.sampleSequence = UINT32_MAX;
    sample.readIntervalMs = 60000;
    uptime = UINT64_MAX;
    request(R"("command":"status")", UINT32_MAX - 2);
    assert(response["v"].size() == 8 && response["s"] == UINT32_MAX && response["i"] == 60000);
    assert(response["w"] == false && response["m"] == true && response["age"] == uptime - 3000);
    auto &s = sample.sensors;
    s.temp_c = s.humidity = s.water_temp_c = s.tds_ppm = s.lux = s.ph_val = s.wl_percent = s.vpd_kpa =
        -std::numeric_limits<float>::max();
    request(R"("command":"status")", UINT32_MAX - 1);
    assert(response["v"].size() == 8 && response["s"] == UINT32_MAX && response["i"] == 60000);
    s_session.error = "cloud_unavailable";
    request(R"("command":"status")", UINT32_MAX);
    assert(response["code"] == "cloud_unavailable" && response["state"] == "error" && response["v"].size() == 8);
    assert(response["m"] == true && response["w"] == false && response["seq"] == UINT32_MAX);
    assert(response["age"] == uptime - 3000 && response["challenge"] == s_challenge);
    std::cout << "Measured BLE dashboard values, sample metadata, Wi-Fi and maximum-size encrypted frames passed.\n";
    std::cout << "Verified pairing session, replay checks, GATT pages, live readings and retry passed.\n";
}
'''

with tempfile.TemporaryDirectory() as folder:
    source, binary = Path(folder) / "test.cpp", Path(folder) / "test.exe"
    source.write_text(FIXTURE, encoding="utf-8")
    subprocess.run([shutil.which("g++"), "-std=c++17", "-I", str(ROOT / "src/core"), "-I",
                    str(ROOT / ".pio/libdeps/esp32-s3-n16r8/ArduinoJson/src"), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
