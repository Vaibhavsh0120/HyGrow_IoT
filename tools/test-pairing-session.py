"""Exercise the firmware session dispatcher with fixture keys and a mock radio."""
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = (ROOT / "src/core/device_pairing.cpp").read_text(encoding="utf-8")


def fragment(start, stop):
    left = SOURCE.index(start)
    return SOURCE[left:SOURCE.index(stop, left)]


FIXTURE = r'''
#include "pairing_wifi.h"
#include "pairing_session.h"
#include <string>
#include <cassert>
#include <cmath>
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
struct { int status() { return 0; } String SSID() { return ""; } } WiFi;
String connected;
void connect(const Credentials &record) { connected = record.ssid; }
uint32_t millis() { return 1000; }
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
struct Sample {
    int sampleSequence = 1, sampledUptimeMs = 3000;
    struct {
        float temp_c = 23.456, humidity = 66.5, water_temp_c = 20, tds_ppm = 980, lux = 82000;
        float ph_val = NAN, wl_percent = 100, vpd_kpa = 1.2;
    } sensors;
};
Sample telemetryRead() { return {}; }
uint64_t telemetryUptimeMs() { return 3800; }
int telemetrySensorStatus(const Sample &, SensorID id) { return id == S_WL ? 0 : 1; }
bool checkAccess(const String &value) { return value == "fixture"; }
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
    assert(measureJson(doc) * 2 + 90 <= 512);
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
    request(R"("ownershipEpoch":4,"adminPassword":"wrong")");
    assert(response["code"] == "admin_password" && !s_session.active());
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
    request(R"("command":"join","ssid":"new-network","password":"bad")", ++seq);
    assert(response["code"] == "invalid_wifi" && s_state == JoinState::Idle);
    request(R"("command":"join","ssid":"new-network","password":"incorrect")", ++seq);
    assert(connected == "new-network" && response["state"] == "joining" && s_recoveringWifi);
    request(R"("command":"status")", ++seq);
    assert(response["state"] == "joining" && response["age"] == 800 && response["v"].size() == 8);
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
    request(R"("command":"join","ssid":"online","password":"test-pass")", 4);
    assert(!s_current.ownershipEpoch && s_candidate.ownershipEpoch == 1 && connected == "online");
    s_state = JoinState::Completing;
    request(R"("command":"stop")", 5);
    assert(response["code"] == "busy" && s_session.active());
    finishPairing();
    assert(response["state"] == "paired" && response["seq"] == 5 && !pairingWindowOpen() && !s_session.active());
    std::cout << "Verified pairing session, replay checks, GATT pages, live readings and retry passed.\n";
}
'''

with tempfile.TemporaryDirectory() as folder:
    source, binary = Path(folder) / "test.cpp", Path(folder) / "test.exe"
    source.write_text(FIXTURE, encoding="utf-8")
    subprocess.run([shutil.which("g++"), "-std=c++17", "-I", str(ROOT / "src/core"), "-I",
                    str(ROOT / ".pio/libdeps/esp32-s3-n16r8/ArduinoJson/src"), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
