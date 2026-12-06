#include "device_pairing.h"
#include "coolify_tls.h"
#include "firmware_update.h"
#include "pairing_crypto.h"
#include "pairing_outbox.h"
#include "pairing_wifi.h"
#include "state.h"
#include "task_network_internal.h"
#include "telemetry.h"
#include "../utils/led_status.h"
#include <AsyncJson.h>
#include <BLE2902.h>
#include <BLEDevice.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <atomic>
#include <esp_wifi.h>
#include <mdns.h>
#include <sys/time.h>
#include <utility>

#ifndef HYGROW_OTA_BOOTLOADER_BYTES
#define HYGROW_OTA_BOOTLOADER_BYTES 0
#endif
#ifndef HYGROW_OTA_BOOTLOADER_SHA256_HEX
#define HYGROW_OTA_BOOTLOADER_SHA256_HEX ""
#endif

namespace {
constexpr char serviceUuid[] = "3cee0001-4819-4b53-83bd-3ba4284b1fb5";
constexpr char infoUuid[] = "3cee0002-4819-4b53-83bd-3ba4284b1fb5";
constexpr char writeUuid[] = "3cee0003-4819-4b53-83bd-3ba4284b1fb5";
constexpr char replyUuid[] = "3cee0004-4819-4b53-83bd-3ba4284b1fb5";
constexpr char networksUuid[] = "3cee0005-4819-4b53-83bd-3ba4284b1fb5";
constexpr char statusPath[] = "/api/owned-status";
constexpr char resetAdminPassword[] = "hygrowadmin";
constexpr size_t doctorPasswordMax = 64;
constexpr uint32_t recordMagic = 0x48595031;
constexpr uint32_t windowMs = 5 * 60 * 1000;
constexpr uint32_t windowMarker = uint32_t{1} << 31;
constexpr uint32_t windowClockMask = windowMarker - 1;
constexpr uint32_t joinTimeoutMs = 25000;
constexpr uint32_t claimRetryMs = 2000;
constexpr uint32_t claimTimeoutMs = 120000;
constexpr size_t maxFrame = 2500;

struct Credentials {
    uint32_t magic = recordMagic;
    uint32_t resetCounter = 0;
    uint32_t ownershipEpoch = 0;
    char ssid[33] {};
    char password[65] {};
    char claimId[65] {};
    char ownerUid[129] {};
    uint8_t reservedIdentity[129] {};
    uint8_t reservedAuth[1024] {}; // Keep the persisted record layout for existing boards.
    uint8_t lanKey[32] {};
};

struct CloudAccessToken {
    String value;
    uint32_t refreshedAt = 0;
    uint32_t ttlMs = 0;
};

enum class JoinState { Idle, Joining, Pending, Completing };

Preferences s_storage;
SemaphoreHandle_t s_lock;
struct Lock {
    Lock() { xSemaphoreTake(s_lock, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_lock); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
};
bool s_enabled = false;
bool s_storageReady = false;
bool s_updateReady = false;
uint8_t s_bootstrap[32];
String s_backend;
char s_deviceId[32];
Credentials s_current;
Credentials s_candidate;
JoinState s_state = JoinState::Idle;
uint32_t s_connectStarted = 0;
uint32_t s_retryAt = 0;
uint64_t s_expiresAt = 0;
bool s_clockStarted = false;
std::atomic_bool s_toggleRequested {false};
std::atomic_bool s_resetRequested {false};
std::atomic<int32_t> s_pairingConnection {-1};
std::atomic<const char *> s_cloudError {"Waiting for a successful cloud upload."};
std::atomic<uint32_t> s_lastCloudOk {0};
BLEServer *s_server;
BLEAdvertising *s_advertising;
BLECharacteristic *s_info;
BLECharacteristic *s_reply;
BLECharacteristic *s_networks;
bool s_advertisingNow = false;
// Reserve the high bit for the open marker, leaving a wrap-safe clock in the low bits.
std::atomic<uint32_t> s_windowStart {0};
bool s_openedRecovery = false;
bool s_recoveringWifi = false;
uint32_t s_lostAt = 0;
uint32_t s_lastScan = 0;
IPAddress s_mdnsAddress;
String s_label;
String s_challenge;
String s_input;
String s_frame;
CloudAccessToken s_token;
TelemetryClockAnchor s_clockAnchor;

struct FactoryEnrollment {
    char backend[256] {};
    uint8_t bootstrap[32] {};
    uint32_t bootloaderBytes = 0;
    uint8_t bootloaderSha256[32] {};
};

bool loadFactoryEnrollment()
{
    FactoryEnrollment enrollment;
    const String configured = HYGROW_SETUP_API_URL;
    bool persisted = false;
    if (HYGROW_SETUP_BOOTSTRAP_KEY_HEX[0] || configured.length())
    {
        if (!configured.startsWith("https://") || configured.length() >= sizeof(enrollment.backend) ||
            !pairingCrypto::decode(HYGROW_SETUP_BOOTSTRAP_KEY_HEX, sizeof(enrollment.bootstrap), enrollment.bootstrap)) return false;
        strlcpy(enrollment.backend, configured.c_str(), sizeof(enrollment.backend));
        if (pairingCrypto::decode(HYGROW_OTA_BOOTLOADER_SHA256_HEX, sizeof(enrollment.bootloaderSha256), enrollment.bootloaderSha256))
            enrollment.bootloaderBytes = HYGROW_OTA_BOOTLOADER_BYTES;
        Preferences storage;
        FactoryEnrollment saved;
        if (storage.begin("hygrow_factory", false))
        {
            const bool unchanged = storage.getBytesLength("enrollment") == sizeof(saved) &&
                storage.getBytes("enrollment", &saved, sizeof(saved)) == sizeof(saved) && memcmp(&saved, &enrollment, sizeof(saved)) == 0;
            persisted = unchanged || storage.putBytes("enrollment", &enrollment, sizeof(enrollment)) == sizeof(enrollment);
        }
    }
    else
    {
        Preferences storage;
        if (!storage.begin("hygrow_factory", true) || storage.getBytesLength("enrollment") != sizeof(enrollment) ||
            storage.getBytes("enrollment", &enrollment, sizeof(enrollment)) != sizeof(enrollment)) return false;
        enrollment.backend[sizeof(enrollment.backend) - 1] = '\0';
        if (!String(enrollment.backend).startsWith("https://")) return false;
        persisted = true;
    }
    s_backend = enrollment.backend;
    memcpy(s_bootstrap, enrollment.bootstrap, sizeof(s_bootstrap));
    s_updateReady = persisted && firmwareBootloaderMatches(enrollment.bootloaderSha256, enrollment.bootloaderBytes);
    if (enrollment.bootloaderBytes && !s_updateReady)
        webLog(0, LOG_WARN, "Wireless updates unavailable until bootloader verification succeeds.");
    return true;
}

bool windowOpen(uint32_t now, uint32_t started)
{
    return started && ((now - started) & windowClockMask) < windowMs;
}

bool validId(const char *value, size_t maximum)
{
    if (!value || !*value || strlen(value) > maximum) return false;
    for (const char *ch = value; *ch; ++ch)
    {
        if (!((*ch >= '0' && *ch <= '9') || (*ch >= 'a' && *ch <= 'z') ||
              (*ch >= 'A' && *ch <= 'Z') || *ch == '-' || *ch == '_')) return false;
    }
    return true;
}

bool copyValue(JsonVariantConst value, char *out, size_t capacity, bool allowBlank = false)
{
    if (!value.is<const char *>()) return false;
    const JsonString data = value.as<JsonString>();
    if ((!allowBlank && !data.size()) || data.size() >= capacity ||
        !data.c_str() || strlen(data.c_str()) != data.size()) return false;
    memcpy(out, data.c_str(), data.size() + 1);
    return true;
}

uint64_t epochMs()
{
    timeval wall{};
    gettimeofday(&wall, nullptr);
    if (wall.tv_sec < 1735689600) return 0;
    return uint64_t(wall.tv_sec) * 1000 + uint64_t(wall.tv_usec) / 1000;
}

bool persist(const char *key, const Credentials &value)
{
    return s_storageReady && s_storage.putBytes(key, &value, sizeof(value)) == sizeof(value);
}

bool load(const char *key, Credentials &record)
{
    Credentials value;
    if (!s_storageReady || s_storage.getBytesLength(key) != sizeof(value) ||
        s_storage.getBytes(key, &value, sizeof(value)) != sizeof(value) ||
        value.magic != recordMagic) return false;
    record = value;
    return true;
}

void connect(const Credentials &record)
{
    WiFi.disconnect(false, false);
    if (record.ssid[0]) WiFi.begin(record.ssid, record.password);
}

void status(const char *state, const char *code = nullptr)
{
    if (!s_reply) return;
    JsonDocument doc;
    doc["state"] = state;
    if (code) doc["code"] = code;
    String json;
    serializeJson(doc, json);
    s_reply->setValue(std::string(json.c_str()));
    // The complete value is always available for a GATT read after a short notification.
    if (s_pairingConnection >= 0) s_reply->notify();
}

void refreshChallenge()
{
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    uint32_t counter, ownershipEpoch;
    bool hasSavedWifi;
    String challenge = pairingCrypto::encode(bytes, sizeof(bytes));
    {
        Lock lock;
        s_input = "";
        s_frame = "";
        s_challenge = challenge;
        counter = s_current.resetCounter;
        ownershipEpoch = s_current.ownershipEpoch;
        hasSavedWifi = ownershipEpoch && s_current.ssid[0];
    }
    const String input = "pair-v1\n" + String(s_deviceId) + "\n" + String(counter) + "\n" + challenge;
    JsonDocument doc;
    doc["deviceId"] = s_deviceId;
    doc["resetCounter"] = counter;
    doc["ownershipEpoch"] = ownershipEpoch;
    doc["hasSavedWifi"] = hasSavedWifi;
    doc["challenge"] = challenge;
    doc["proof"] = pairingCrypto::sign(s_bootstrap, input);
    String json;
    serializeJson(doc, json);
    s_info->setValue(std::string(json.c_str()));
}

class ServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer *server, esp_ble_gatts_cb_param_t *params) override
    {
        int32_t empty = -1;
        if (!pairingWindowOpen() || !s_pairingConnection.compare_exchange_strong(empty, params->connect.conn_id) ||
            !pairingWindowOpen())
        {
            server->disconnect(params->connect.conn_id);
            return;
        }
        refreshChallenge();
        status("ready");
    }
    void onDisconnect(BLEServer *, esp_ble_gatts_cb_param_t *params) override
    {
        Lock lock;
        int32_t connection = params->disconnect.conn_id;
        if (!s_pairingConnection.compare_exchange_strong(connection, -1)) return;
        // Invalidate a partial request and let an accepted join finish.
        s_input = "";
        s_frame = "";
        s_challenge = "";
    }
};

class WriteCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *value, esp_ble_gatts_cb_param_t *params) override
    {
        const auto bytes = value->getValue();
        if (bytes.empty()) return;
        Lock lock;
        if (s_pairingConnection != params->write.conn_id || !pairingWindowOpen() ||
            s_frame.length() || s_state != JoinState::Idle) return;
        for (size_t i = 0; i < bytes.size(); ++i)
        {
            if (bytes[i] == '\0' || s_input.length() >= maxFrame)
            {
                s_input = "";
                return;
            }
            if (bytes[i] == '\n')
            {
                if (i + 1 == bytes.size()) s_frame = s_input;
                s_input = "";
                return;
            }
            s_input += bytes[i];
        }
    }
};

ServerCallbacks s_serverCallbacks;
WriteCallbacks s_writeCallbacks;

void initBluetooth()
{
    if (s_advertising) return;
    BLEDevice::init(s_label.c_str());
    BLEDevice::setMTU(517);
    s_server = BLEDevice::createServer();
    s_server->setCallbacks(&s_serverCallbacks);
    auto *service = s_server->createService(BLEUUID(serviceUuid), 20);
    s_info = service->createCharacteristic(infoUuid, BLECharacteristic::PROPERTY_READ);
    auto *write = service->createCharacteristic(writeUuid, BLECharacteristic::PROPERTY_WRITE);
    write->setCallbacks(&s_writeCallbacks);
    s_reply = service->createCharacteristic(replyUuid, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
    s_reply->addDescriptor(new BLE2902());
    s_networks = service->createCharacteristic(networksUuid, BLECharacteristic::PROPERTY_READ);
    s_networks->setValue(std::string("[]"));
    service->start();
    s_advertising = s_server->getAdvertising();
    BLEAdvertisementData adv, scan;
    adv.setFlags(ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT);
    adv.setCompleteServices(BLEUUID(serviceUuid));
    scan.setName(std::string(s_label.c_str()));
    s_advertising->setAdvertisementData(adv);
    s_advertising->setScanResponseData(scan);
    s_advertising->setScanResponse(true);
}

void disconnectPairingClient()
{
    {
        Lock lock;
        s_input = "";
        s_frame = "";
        s_challenge = "";
    }
    const auto connection = s_pairingConnection.exchange(-1);
    if (connection >= 0) s_server->disconnect(static_cast<uint16_t>(connection));
}

void openWindow(JoinState job = JoinState::Idle)
{
    initBluetooth();
    if (job == JoinState::Idle) disconnectPairingClient();
    s_windowStart = millis() | windowMarker;
}

void closeWindow()
{
    // Stop discovery and writes. A connected app may still be reading its result.
    s_windowStart = 0;
}

void updateWifiScan(uint32_t now)
{
    if (!s_networks) return;
    const auto count = WiFi.scanComplete();
    if (count < 0)
    {
        if (count != WIFI_SCAN_RUNNING && (!s_lastScan || now - s_lastScan >= 25000))
        {
            s_lastScan = now;
            WiFi.scanNetworks(true, false);
        }
        return;
    }
    JsonDocument doc;
    JsonArray networks = doc.to<JsonArray>();
    for (int i = 0; i < count && networks.size() < 10; ++i)
    {
        const String ssid = WiFi.SSID(i);
        if (!ssid.length()) continue;
        bool seen = false;
        for (JsonVariantConst candidate : networks)
            if (candidate.as<String>() == ssid) { seen = true; break; }
        if (!seen) networks.add(ssid);
        if (measureJson(doc) > 475) { networks.remove(networks.size() - 1); break; }
    }
    String encoded;
    serializeJson(doc, encoded);
    s_networks->setValue(std::string(encoded.c_str()));
    WiFi.scanDelete();
}

void processFrame(const String &frame)
{
    JsonDocument incoming, claim, wifi;
    if (deserializeJson(incoming, frame, DeserializationOption::NestingLimit(4)))
    {
        status("error", "invalid_request");
        return;
    }
    if (incoming["action"] == "identify")
    {
        ledBlink(0, 180, 255, 2, 100, 100);
        return;
    }
    Credentials prior;
    String challenge;
    {
        Lock lock;
        prior = s_current;
        challenge = s_challenge;
    }
    Credentials candidate;
    uint8_t pairingKey[32]{};
    const auto action = incoming["action"] | "";
    const bool recover = strcmp(action, "recover_wifi") == 0;
    const bool changeAdmin = strcmp(action, "change_admin") == 0;
    if (recover || changeAdmin)
    {
        if (!prior.ownershipEpoch || !challenge.length() ||
            !pairingCrypto::decrypt(prior.lanKey, incoming["wifi"], 640, wifi) ||
            wifi["challenge"].as<String>() != challenge || strcmp(wifi["action"] | "", action) != 0 ||
            wifi["ownershipEpoch"].as<uint32_t>() != prior.ownershipEpoch)
        {
            status("error", "invalid_claim");
            return;
        }
        const String supplied = wifi["adminPassword"] | "";
        if (supplied.length() > doctorPasswordMax || !auth_check_password(supplied))
        {
            status("error", "admin_password");
            return;
        }
        if (changeAdmin)
        {
            const String replacement = wifi["newAdminPassword"] | "";
            if (replacement.length() < 8 || replacement.length() > doctorPasswordMax)
            {
                status("error", "admin_new_password");
                return;
            }
            if (!auth_store_password(replacement))
            {
                status("error", "storage");
                return;
            }
            auth_reset_session_and_lockout();
            refreshChallenge();
            status("paired");
            return;
        }
        candidate = prior;
    }
    else
    {
    if (!challenge.length() || !pairingCrypto::decrypt(s_bootstrap, incoming["sealed"], 780, claim) ||
        claim["deviceId"] != s_deviceId || claim["challenge"].as<String>() != challenge ||
        !claim["resetCounter"].is<uint32_t>() || claim["resetCounter"].as<uint32_t>() != prior.resetCounter ||
        !claim["ownershipEpoch"].is<uint32_t>() || !claim["expiresAt"].is<uint64_t>() ||
        !copyValue(claim["ownerUid"], candidate.ownerUid, sizeof(candidate.ownerUid)) ||
        !copyValue(claim["claimId"], candidate.claimId, sizeof(candidate.claimId)) ||
        !validId(candidate.claimId, sizeof(candidate.claimId) - 1) ||
        !pairingCrypto::decode(claim["pairingKey"] | "", sizeof(pairingKey), pairingKey) ||
        !pairingCrypto::decode(claim["lanKey"] | "", sizeof(candidate.lanKey), candidate.lanKey))
    {
        status("error", "invalid_claim");
        return;
    }
    const uint64_t until = claim["expiresAt"].as<uint64_t>();
    const uint64_t now = epochMs();
    candidate.resetCounter = prior.resetCounter;
    candidate.ownershipEpoch = claim["ownershipEpoch"].as<uint32_t>();
    if (!candidate.ownershipEpoch || !until || (now && until <= now) ||
        (prior.ownershipEpoch && (candidate.ownershipEpoch != prior.ownershipEpoch ||
          strcmp(candidate.ownerUid, prior.ownerUid) != 0 ||
          !pairingCrypto::verify(prior.lanKey, "recovery", pairingCrypto::sign(candidate.lanKey, "recovery").c_str()))) ||
        strcmp(prior.claimId, candidate.claimId) == 0)
    {
        status("error", "invalid_claim");
        return;
    }
    if (!pairingCrypto::decrypt(pairingKey, incoming["wifi"], 640, wifi))
    {
        status("error", "invalid_wifi");
        return;
    }
    const String supplied = wifi["adminPassword"] | "";
    if (supplied.length() > doctorPasswordMax || !auth_check_password(supplied))
    {
        status("error", "admin_password");
        return;
    }
    }
    const auto wifiChoice = pairingWifiChoice(wifi.as<JsonObjectConst>(), prior.ownershipEpoch && prior.ssid[0]);
    if (wifiChoice == PairingWifiChoice::Invalid || wifiChoice == PairingWifiChoice::NoSavedNetwork)
    {
        status("error", wifiChoice == PairingWifiChoice::Invalid ? "invalid_wifi" : "saved_wifi_unavailable");
        return;
    }
    const bool useSavedWifi = wifiChoice == PairingWifiChoice::SavedNetwork;
    if (useSavedWifi)
    {
        memcpy(candidate.ssid, prior.ssid, sizeof(candidate.ssid));
        memcpy(candidate.password, prior.password, sizeof(candidate.password));
    }
    else if (!copyValue(wifi["ssid"], candidate.ssid, sizeof(candidate.ssid)) ||
        !copyValue(wifi["password"], candidate.password, sizeof(candidate.password), true) ||
        (candidate.password[0] && strlen(candidate.password) < 8))
    {
        status("error", "invalid_wifi");
        return;
    }
    bool accepted = false;
    {
        Lock lock;
        if (s_challenge == challenge && s_state == JoinState::Idle && pairingWindowOpen() && !s_resetRequested)
        {
            s_candidate = candidate;
            s_state = JoinState::Joining;
            s_recoveringWifi = recover;
            s_expiresAt = recover ? 0 : claim["expiresAt"].as<uint64_t>();
            s_connectStarted = millis();
            accepted = true;
        }
    }
    if (!accepted) return;
    status("joining");
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) esp_wifi_scan_stop();
    WiFi.scanDelete();
    if (!useSavedWifi || WiFi.status() != WL_CONNECTED || WiFi.SSID() != prior.ssid) connect(candidate);
}

void failClaim(const char *reason)
{
    Credentials prior;
    {
        Lock lock;
        if (s_storageReady) s_storage.remove("pending");
        prior = s_current;
        s_candidate = Credentials{};
        s_state = JoinState::Idle;
        s_recoveringWifi = false;
    }
    status("error", reason);
    connect(prior);
}

int post(const String &url, const String &payload, String &reply, const String &bearer = "")
{
    if (!url.startsWith("https://") || !epochMs() || WiFi.status() != WL_CONNECTED) return 0;
    WiFiClientSecure client;
#ifdef HYGROW_SETUP_ROOT_CA
    client.setCACert(HYGROW_SETUP_ROOT_CA);
#else
    client.setCACert(COOLIFY_ROOT_CA);
#endif
    client.setHandshakeTimeout(6);
    HTTPClient http;
    http.setConnectTimeout(5000);
    http.setTimeout(6000);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    if (!http.begin(client, url)) return 0;
    if (bearer.length()) http.addHeader("Authorization", "Bearer " + bearer);
    http.addHeader("Content-Type", "application/json");
    const int code = http.POST(payload);
    if (code >= 200 && code < 300 && http.getSize() <= 8192) reply = http.getString();
    http.end();
    return code;
}

String jsonString(const JsonDocument &doc)
{
    String data;
    serializeJson(doc, data);
    return data;
}

String api(const char *path)
{
    String base = s_backend;
    if (base.endsWith("/")) base.remove(base.length() - 1);
    return base + "/api/device-setup/" + path;
}

bool setAccessToken(CloudAccessToken &out, const char *value, uint32_t seconds)
{
    if (seconds < 60 || seconds > 3600) return false;
    out.value = value;
    out.refreshedAt = millis();
    out.ttlMs = (seconds - 30) * 1000;
    return out.value.length() == strlen(value);
}

bool base64UrlCharacters(const char *begin, const char *end)
{
    for (; begin != end; ++begin)
    {
        const char ch = *begin;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_')) return false;
    }
    return true;
}

bool parseBackendToken(JsonVariantConst data, CloudAccessToken &out)
{
    const JsonString value = data["backendToken"].as<JsonString>();
    const char *bearer = value.c_str();
    if (!bearer || value.size() > 1073 || strlen(bearer) != value.size() ||
        strncmp(bearer, "hgd1.", 5) != 0 || !data["expiresIn"].is<uint32_t>()) return false;
    const char *payload = bearer + 5;
    const char *separator = strchr(payload, '.');
    const char *end = bearer + value.size();
    if (!separator || separator == payload || separator - payload > 1024 || end - separator != 44 ||
        !base64UrlCharacters(payload, separator) || !base64UrlCharacters(separator + 1, end)) return false;
    return setAccessToken(out, bearer, data["expiresIn"].as<uint32_t>());
}

bool complete(const Credentials &input, Credentials &result, bool &rejected, CloudAccessToken &out)
{
    JsonDocument body;
    const String id = s_deviceId;
    body["deviceId"] = id;
    body["claimId"] = input.claimId;
    body["proof"] = pairingCrypto::sign(s_bootstrap, "complete-v1\n" + id + "\n" + input.claimId);
    String reply;
    const int code = post(api("complete"), jsonString(body), reply);
    rejected = code == 400 || code == 401 || code == 403 || code == 409 || code == 410;
    if (code < 200 || code >= 300) return false;
    JsonDocument identity;
    if (reply.length() > 8192 || deserializeJson(identity, reply, DeserializationOption::NestingLimit(3)) ||
        identity["deviceId"].as<String>() != id ||
        !identity["ownershipEpoch"].is<uint32_t>() ||
        identity["ownershipEpoch"].as<uint32_t>() != input.ownershipEpoch) return false;
    if (!parseBackendToken(identity.as<JsonVariantConst>(), out)) return false;
    result = input;
    return true;
}

bool renewBackendToken(const Credentials &record, CloudAccessToken &out)
{
    const uint64_t timestamp = epochMs();
    if (!timestamp) return false;
    char message[80];
    const int length = snprintf(message, sizeof(message), "token-v1\n%s\n%lu\n%llu", s_deviceId,
        static_cast<unsigned long>(record.ownershipEpoch), static_cast<unsigned long long>(timestamp));
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(message)) return false;
    const String proof = pairingCrypto::sign(s_bootstrap, message);
    if (proof.length() != 64) return false;
    JsonDocument body;
    body["deviceId"] = s_deviceId;
    body["ownershipEpoch"] = record.ownershipEpoch;
    body["timestamp"] = timestamp;
    body["proof"] = proof;
    String reply;
    const int code = post(api("token"), jsonString(body), reply);
    JsonDocument response;
    return code >= 200 && code < 300 && reply.length() <= 8192 &&
        !deserializeJson(response, reply, DeserializationOption::NestingLimit(3)) &&
        parseBackendToken(response.as<JsonVariantConst>(), out);
}

bool token(const Credentials &record)
{
    if (s_token.value.length() && millis() - s_token.refreshedAt < s_token.ttlMs) return true;
    s_token = {};
    CloudAccessToken renewed;
    if (!renewBackendToken(record, renewed)) return false;
    Lock lock;
    if (strcmp(s_current.claimId, record.claimId) != 0 || s_resetRequested) return false;
    s_token = std::move(renewed);
    return true;
}

bool currentReading(SavedTelemetry &reading)
{
    const auto snapshot = telemetryRead();
    const uint64_t uptime = telemetryUptimeMs();
    const uint64_t now = epochMs();
    if (!snapshot.sampleSequence || uptime < snapshot.sampledUptimeMs) return false;
    const auto age = uptime - snapshot.sampledUptimeMs;
    if (age > 60000) return false;
    if (now && !s_clockAnchor.wallTimeMs)
    {
        s_clockAnchor.wallTimeMs = now;
        s_clockAnchor.uptimeMs = uptime;
        strlcpy(s_clockAnchor.bootId, snapshot.bootId, sizeof(s_clockAnchor.bootId));
    }
    reading = {now > age ? now - age : 0, uptime, snapshot};
    return true;
}

int sendTelemetry(Credentials &record, const SavedTelemetry &reading, bool current)
{
    if (s_resetRequested || !token(record)) return 0;
    JsonDocument inner, request;
    inner["ownershipEpoch"] = record.ownershipEpoch;
    inner["capturedAt"] = reading.capturedAt;
    JsonObject status = inner["status"].to<JsonObject>();
    writeTelemetryJson(status, reading.snapshot, reading.recordedUptime);
    status["uploadIntervalMs"] = currentConfig.interval_cloud_ms;
    if (current) status["firmwareOtaReady"] = s_updateReady && firmwareSlotsReady();
    if (inner.overflowed()) return 0;
    const String payload = jsonString(inner);
    request["deviceId"] = s_deviceId;
    request["payload"] = payload;
    request["proof"] = pairingCrypto::sign(s_bootstrap, "telemetry-v1\n" + payload);
    String reply;
    const int code = post(api("telemetry"), jsonString(request), reply, s_token.value);
    if (code == 401 || code == 403) s_token = {};
    return code;
}

bool sampleHasMeasuredSensor(const TelemetrySnapshot &snapshot)
{
    for (int i = 0; i < S_COUNT; ++i)
        if (!snapshot.simulated[i] && telemetrySensorStatus(snapshot, static_cast<SensorID>(i)) == 1) return true;
    return false;
}

String allowedWebOrigin(AsyncWebServerRequest *request)
{
    const auto *header = request->getHeader("Origin");
    if (!header) return {};
    const String &backend = s_backend;
    const int path = backend.indexOf('/', 8); // after https://
    const String origin = path < 0 ? backend : backend.substring(0, path);
    return header->value() == origin ? origin : String();
}

void sendOwnedStatus(AsyncWebServerRequest *request, int code, const String &origin, const String &body = "")
{
    auto *response = request->beginResponse(code, "application/json", body);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Vary", "Origin");
    if (origin.length()) response->addHeader("Access-Control-Allow-Origin", origin);
    request->send(response);
}

void ownedStatus(AsyncWebServerRequest *request, JsonVariant &value)
{
    const String origin = allowedWebOrigin(request);
    if (request->hasHeader("Origin") && !origin.length()) {
        sendOwnedStatus(request, 403, origin);
        return;
    }
    Credentials owner;
    {
        Lock lock;
        owner = s_current;
    }
    const auto nonce = value["nonce"] | "";
    uint8_t nonceBytes[16];
    const bool revealWifi = value["wifiAccess"].is<JsonObjectConst>();
    const char *purpose = revealWifi ? "lan-wifi-v1\n" : "lan-v1\n";
    if (!owner.ownershipEpoch || s_resetRequested || !value["ownershipEpoch"].is<uint32_t>() ||
        value["ownershipEpoch"].as<uint32_t>() != owner.ownershipEpoch ||
        (strlen(nonce) != 24 && strlen(nonce) != 32) ||
        !pairingCrypto::decode(nonce, strlen(nonce) / 2, nonceBytes) ||
        !pairingCrypto::verify(owner.lanKey, String(purpose) + s_deviceId + "\n" +
            String(owner.ownershipEpoch) + "\n" + nonce, value["proof"] | ""))
    {
        sendOwnedStatus(request, 403, origin);
        return;
    }
    JsonDocument packet, encrypted;
    packet["requestNonce"] = nonce;
    packet["ownershipEpoch"] = owner.ownershipEpoch;
    const auto snapshot = telemetryRead();
    auto status = packet["status"].to<JsonObject>();
    writeTelemetryJson(status, snapshot, telemetryUptimeMs());
    status["savedWifiSsid"] = owner.ssid;
    if (revealWifi)
    {
        // Credential reads require local physical access and the device admin password.
        // Keep them separate from routine encrypted telemetry, including reconnect polling.
        static std::atomic<uint32_t> lastWifiRead {0};
        const uint32_t now = millis();
        uint32_t previous = lastWifiRead.load();
        if (!pairingWindowOpen() || !owner.ssid[0] ||
            (previous && now - previous < 3000) || !lastWifiRead.compare_exchange_strong(previous, now))
        {
            sendOwnedStatus(request, 403, origin);
            return;
        }
        JsonDocument authorization;
        if (!pairingCrypto::decrypt(owner.lanKey, value["wifiAccess"], 384, authorization) ||
            authorization["nonce"].as<String>() != nonce ||
            authorization["action"].as<String>() != "reveal_wifi")
        {
            sendOwnedStatus(request, 403, origin);
            return;
        }
        const String supplied = authorization["adminPassword"] | "";
        if (!supplied.length() || supplied.length() > doctorPasswordMax || !auth_check_password(supplied))
        {
            sendOwnedStatus(request, 403, origin);
            return;
        }
        {
            Lock lock;
            if (s_resetRequested || s_current.ownershipEpoch != owner.ownershipEpoch ||
                strcmp(s_current.ssid, owner.ssid) || strcmp(s_current.password, owner.password))
            {
                sendOwnedStatus(request, 409, origin);
                return;
            }
        }
        status["savedWifiPassword"] = owner.password;
    }
    if (packet.overflowed() ||
        !pairingCrypto::encrypt(owner.lanKey, jsonString(packet), encrypted.to<JsonObject>()))
    {
        sendOwnedStatus(request, 503, origin);
        return;
    }
    sendOwnedStatus(request, 200, origin, jsonString(encrypted));
}
}

bool pairingEnabled() { return s_enabled; }
bool pairingHasOwner()
{
    if (!s_enabled || !s_lock || !s_storageReady) return false;
    Lock lock;
    return s_current.ownershipEpoch > 0;
}
const char *pairingDeviceId() { return s_deviceId; }
const char *pairingCloudLastError()
{
    if (!s_enabled) return "This board is local-only.";
    if (!s_lock || !s_storageReady) return "Cloud setup storage is unavailable.";
    if (WiFi.status() != WL_CONNECTED) return "Waiting for Wi-Fi.";
    const char *error = s_cloudError;
    return error ? error : "";
}
uint32_t pairingCloudLastOk() { return s_lastCloudOk; }

void pairingInit(AsyncWebServer &server)
{
    const auto initial = telemetryRead();
    strlcpy(s_deviceId, initial.hardwareId, sizeof(s_deviceId));
    s_enabled = validId(s_deviceId, sizeof(s_deviceId) - 1) && loadFactoryEnrollment();
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    if (!s_enabled)
    {
        if (HYGROW_SETUP_BOOTSTRAP_KEY_HEX[0] || HYGROW_SETUP_API_URL[0])
        {
            webLog(0, LOG_ERR, "Bluetooth setup configuration is incomplete.");
            return;
        }
        if (currentConfig.wifi_ssid[0]) WiFi.begin(currentConfig.wifi_ssid, currentConfig.wifi_pass);
        return;
    }

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock)
    {
        webLog(0, LOG_ERR, "Bluetooth setup could not allocate runtime state.");
        return;
    }
    s_storageReady = s_storage.begin("hygrow_owner", false);
    if (!s_storageReady)
    {
        webLog(0, LOG_ERR, "Bluetooth setup could not open owner storage.");
        return;
    }
    load("owner", s_current);
    if (!s_current.ownershipEpoch) s_cloudError = "Pair this board in the HyGrow app to start uploading.";
    if (!auth_is_configured()) auth_set_password(resetAdminPassword);
    char name[15];
    snprintf(name, sizeof(name), "HyGrow-%04X", unsigned(ESP.getEfuseMac() & 0xffff));
    s_label = name;
    if (load("pending", s_candidate) && s_candidate.resetCounter == s_current.resetCounter &&
        strcmp(s_candidate.claimId, s_current.claimId) != 0 && s_candidate.claimId[0])
    {
        s_state = JoinState::Joining;
        s_connectStarted = millis();
        connect(s_candidate);
    }
    else if (s_current.ownershipEpoch)
        connect(s_current);
    else
        openWindow();

    server.on(statusPath, HTTP_OPTIONS, [](AsyncWebServerRequest *request) {
        const String origin = allowedWebOrigin(request);
        if (!origin.length()) {
            sendOwnedStatus(request, 403, origin);
            return;
        }
        auto *response = request->beginResponse(204);
        response->addHeader("Vary", "Origin");
        response->addHeader("Access-Control-Allow-Origin", origin);
        response->addHeader("Access-Control-Allow-Methods", "POST");
        response->addHeader("Access-Control-Allow-Headers", "Content-Type");
        request->send(response);
    });
    auto *handler = new AsyncCallbackJsonWebHandler(statusPath, ownedStatus);
    handler->setMethod(HTTP_POST);
    handler->setMaxContentLength(512);
    server.addHandler(handler);
}

const char *pairingNetworkStatus()
{
    if (WiFi.status() == WL_CONNECTED) return "connected";
    if (pairingWindowOpen()) return "pairing";
    return "disconnected";
}

bool pairingWindowOpen()
{
    const auto started = s_windowStart.load();
    return windowOpen(millis(), started);
}

void pairingRequestToggleWindow()
{
    s_toggleRequested = true;
}

void pairingRequestReset()
{
    s_resetRequested = true;
}

bool pairingClearOwnership()
{
    if (!s_enabled) return state_clear_wifi();
    if (!s_lock) return false;
    {
        Lock lock;
        if (s_current.resetCounter == UINT32_MAX) return false;
        Credentials cleared;
        cleared.resetCounter = s_current.resetCounter + 1;
        if (!persist("owner", cleared)) return false;
        s_current = cleared;
        if (s_storageReady) s_storage.remove("pending");
    }
    s_cloudError = "Pair this board in the HyGrow app to start uploading.";
    s_lastCloudOk = 0;
    state_clear_wifi();
    WiFi.disconnect(false, true);
    return true;
}

void pairingNetworkLoop()
{
    if (s_resetRequested)
    {
        if (pairingClearOwnership())
        {
            auth_reset();
            auth_set_password(resetAdminPassword);
            ESP.restart();
        }
        s_resetRequested = false;
        webLog(0, LOG_ERR, "Owner reset failed to save.");
    }
    if (!s_enabled || !s_lock || !s_storageReady) return;

    const uint32_t now = millis();
    const bool online = WiFi.status() == WL_CONNECTED;
    const IPAddress ip = online ? WiFi.localIP() : IPAddress{};
    JoinState job;
    Credentials owner, candidate;
    {
        Lock lock;
        job = s_state;
        owner = s_current;
        candidate = s_candidate;
    }
    if (online && !s_clockStarted)
    {
        configTime(0, 0, "time.google.com", "pool.ntp.org", "time.nist.gov");
        s_clockStarted = true;
    }
    // Rebind the service when DHCP provides a different address.
    const bool shouldAdvertiseLan = online && owner.ownershipEpoch;
    if (s_mdnsAddress && (!shouldAdvertiseLan || ip != s_mdnsAddress))
    {
        MDNS.end();
        s_mdnsAddress = IPAddress{};
    }
    if (shouldAdvertiseLan && !s_mdnsAddress && MDNS.begin(s_label.c_str()))
    {
        MDNS.setInstanceName(s_label);
        MDNS.addService("hygrow", "tcp", 80);
        MDNS.addServiceTxt("hygrow", "tcp", "deviceId", pairingDeviceId());
        MDNS.addServiceTxt("hygrow", "tcp", "path", statusPath);
        // Keep the familiar short hostname and give each board its own address for automatic discovery.
        mdns_ip_addr_t address {};
        address.addr.type = ESP_IPADDR_TYPE_V4;
        address.addr.u_addr.ip4.addr = ESP_IP4TOADDR(ip[0], ip[1], ip[2], ip[3]);
        if (mdns_delegate_hostname_add(pairingDeviceId(), &address) != ESP_OK)
            webLog(0, LOG_WARN, "Could not advertise the unique local device hostname.");
        s_mdnsAddress = ip;
    }

    const auto started = s_windowStart.load();
    if (started && !windowOpen(now, started)) closeWindow();

    if (online)
    {
        s_openedRecovery = false;
        s_lostAt = 0;
    }
    if (s_toggleRequested.exchange(false))
    {
        // A manual choice takes priority over automatic recovery for this outage.
        if (!online && owner.ownershipEpoch) s_openedRecovery = true;
        if (pairingWindowOpen()) closeWindow();
        else openWindow(job);
    }
    else if (!online && owner.ownershipEpoch && job == JoinState::Idle)
    {
        if (!s_lostAt) s_lostAt = now;
        if (pairingWindowOpen()) s_openedRecovery = true;
        if (!s_openedRecovery && now - s_lostAt >= 15000)
        {
            s_openedRecovery = true;
            openWindow();
        }
    }
    if (s_advertising)
    {
        const bool open = pairingWindowOpen();
        const bool connected = s_pairingConnection >= 0;
        if (!open && s_advertisingNow) { s_advertising->stop(); s_advertisingNow = false; }
        if (connected) s_advertisingNow = false;
        if (open && !connected && !s_advertisingNow && job == JoinState::Idle)
        {
            s_advertising->start();
            s_advertisingNow = true;
        }
        if (open && job == JoinState::Idle) updateWifiScan(now);
    }

    if (job == JoinState::Idle)
    {
        String frame;
        {
            Lock lock;
            frame = s_frame;
            s_frame = "";
        }
        if (frame.length() && pairingWindowOpen()) processFrame(frame);
    }
    else if (job == JoinState::Joining)
    {
        if (online && WiFi.SSID() == candidate.ssid)
        {
            bool saved;
            const bool recoveringWifi = s_recoveringWifi;
            {
                Lock lock;
                saved = persist(recoveringWifi ? "owner" : "pending", s_candidate);
                if (saved)
                {
                    if (recoveringWifi)
                    {
                        s_current = s_candidate;
                        s_candidate = Credentials{};
                        s_state = JoinState::Idle;
                        s_recoveringWifi = false;
                    }
                    else
                    {
                        s_state = JoinState::Pending;
                        s_retryAt = now;
                    }
                }
            }
            if (!saved) failClaim("storage");
            else if (recoveringWifi)
            {
                refreshChallenge();
                status("paired");
            }
        }
        else if (now - s_connectStarted >= joinTimeoutMs) failClaim("wifi_connection");
    }
    else if (job == JoinState::Pending)
    {
        const uint64_t wall = epochMs();
        if (now - s_connectStarted >= claimTimeoutMs || (wall && s_expiresAt && wall > s_expiresAt + claimTimeoutMs))
            failClaim("claim_expired");
        else if (wall && static_cast<int32_t>(now - s_retryAt) >= 0)
            requestCloudWork();
    }
}

void pairingCloudWork()
{
    if (!s_enabled || !s_lock || !s_storageReady || s_resetRequested) return;
    Credentials record;
    bool pair = false;
    bool canUpload = false;
    {
        Lock lock;
        if (s_state == JoinState::Pending && static_cast<int32_t>(millis() - s_retryAt) >= 0 &&
            WiFi.status() == WL_CONNECTED && epochMs())
        {
            s_state = JoinState::Completing;
            record = s_candidate;
            pair = true;
        }
        else
        {
            record = s_current;
            canUpload = s_state == JoinState::Idle;
        }
    }
    if (!pair)
    {
        if (record.ownershipEpoch)
        {
            selectTelemetryOutbox(record.ownershipEpoch);
            SavedTelemetry reading{};
            const bool hasReading = currentReading(reading);
            const char *error = nullptr;
            if (!canUpload) error = "Device setup is in progress.";
            else if (WiFi.status() != WL_CONNECTED) error = "Waiting for Wi-Fi.";
            else if (!hasReading) error = "Waiting for a fresh sensor sample.";
            else if (!reading.capturedAt) error = "Waiting for clock synchronization.";
            else
            {
                const int code = sendTelemetry(record, reading, true);
                if (code == 401 || code == 403) error = "HyGrow rejected this device's cloud identity.";
                else if (code <= 0) error = "Could not connect to HyGrow cloud.";
                else if (code < 200 || code >= 300) error = "HyGrow cloud could not accept the reading.";
            }
            if (error)
            {
                if (hasReading && sampleHasMeasuredSensor(reading.snapshot)) bufferTelemetry(reading);
            }
            else
            {
                s_lastCloudOk = millis();
                firmwareTrialHealthy();
                if (s_updateReady && s_token.value.length())
                {
                    pollFirmwareUpdate(api("firmware"), s_deviceId, record.ownershipEpoch, s_bootstrap, s_token.value, post,
                        [](uint32_t epoch) {
                            Lock lock;
                            return !s_resetRequested && s_state == JoinState::Idle && s_current.ownershipEpoch == epoch;
                        });
                }
                if (peekTelemetryOutbox(reading, s_clockAnchor))
                {
                    const int archived = sendTelemetry(record, reading, false);
                    if ((archived >= 200 && archived < 300) || archived == 400 || archived == 422)
                        removeTelemetryOutboxEntry();
                }
            }
            s_cloudError = error;
        }
        else if (!record.ownershipEpoch)
        {
            selectTelemetryOutbox(0);
        }
        return;
    }

    Credentials completed;
    CloudAccessToken refreshed;
    bool rejected = false;
    const bool completeOk = complete(record, completed, rejected, refreshed);
    bool saved = false;
    {
        Lock lock;
        if (strcmp(s_candidate.claimId, record.claimId) != 0 || s_resetRequested) return;
        if (completeOk && persist("owner", completed))
        {
            saved = true;
            s_current = completed;
            s_token = std::move(refreshed);
            s_candidate = Credentials{};
            s_state = JoinState::Idle;
            s_storage.remove("pending");
            strlcpy(currentConfig.wifi_ssid, completed.ssid, sizeof(currentConfig.wifi_ssid));
            s_windowStart = 0;
            s_cloudError = "Waiting for a successful cloud upload.";
        }
        else
        {
            s_retryAt = millis() + claimRetryMs;
            s_state = JoinState::Pending;
        }
    }
    if (saved)
    {
        status("paired");
        webLog(0, LOG_INFO, "Bluetooth setup completed.");
    }
    else if (rejected) failClaim("invalid_claim");
}
