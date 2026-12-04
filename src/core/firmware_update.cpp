#include "firmware_update.h"
#include "coolify_tls.h"
#include "pairing_crypto.h"
#include "telemetry.h"
#include "../utils/led_status.h"
#include "../../config.h"
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <esp_flash.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <mbedtls/md.h>
#include <atomic>
#include <string.h>

#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error Wireless firmware updates require an ESP32 bootloader configured for application rollback.
#endif

// Arduino normally confirms the image before setup() runs. HyGrow confirms it only after boot diagnostics and a cloud report.
extern "C" bool verifyRollbackLater() { return true; }

namespace {
constexpr char model[] = "esp32-s3-n16r8";
constexpr uint32_t trialTimeoutMs = 180000;
constexpr uint32_t pollIntervalMs = 30000;
constexpr uint32_t downloadTimeoutMs = 90000;
constexpr uint32_t downloadIdleTimeoutMs = 8000;
std::atomic<bool> pendingTrial {false};
uint32_t trialStarted = 0;
uint32_t lastPoll = 0;
esp_timer_handle_t trialTimer = nullptr;

struct UpdateMarker {
    uint32_t epoch = 0;
    char id[33] {};
    char version[15] {};
};

UpdateMarker loadMarker()
{
    UpdateMarker result;
    Preferences storage;
    if (storage.begin("hygrow_ota", true) && storage.getBytesLength("pending") == sizeof(result))
        storage.getBytes("pending", &result, sizeof(result));
    result.id[32] = '\0';
    result.version[14] = '\0';
    return result;
}

bool saveMarker(const UpdateMarker &marker)
{
    Preferences storage;
    return storage.begin("hygrow_ota", false) && storage.putBytes("pending", &marker, sizeof(marker)) == sizeof(marker);
}

void clearMarker()
{
    Preferences storage;
    if (storage.begin("hygrow_ota", false)) storage.remove("pending");
}

bool versionParts(const char *value, unsigned (&parts)[3])
{
    if (!value || strlen(value) > 14) return false;
    for (size_t i = 0; i < 3; ++i)
    {
        unsigned digits = 0;
        for (; *value >= '0' && *value <= '9'; ++value)
        {
            if (++digits > 4) return false;
            parts[i] = 10 * parts[i] + (*value - '0');
        }
        if (!digits || *value != (i < 2 ? '.' : '\0')) return false;
        if (i < 2) ++value;
    }
    return true;
}

int compareVersions(const unsigned (&left)[3], const unsigned (&right)[3])
{
    for (size_t i = 0; i < 3; ++i)
        if (left[i] != right[i]) return left[i] < right[i] ? -1 : 1;
    return 0;
}

const char *firmwareJobPrefix(bool modePresent, const char *mode, size_t modeLength, const char *version)
{
    unsigned target[3] {}, current[3] {};
    if (!versionParts(version, target) || !versionParts(HYGROW_FIRMWARE_VERSION, current)) return nullptr;
    const int order = compareVersions(target, current);
    if (!modePresent) return order > 0 ? "hygrow-ota-v1\n" : nullptr;

    constexpr char restore[] = "restore";
    constexpr unsigned oldestRestore[3] = {3, 2, 8};
    if (!mode || modeLength != sizeof(restore) - 1 || memcmp(mode, restore, modeLength) != 0 ||
        order >= 0 || compareVersions(target, oldestRestore) < 0) return nullptr;
    return "hygrow-ota-restore-v1\n";
}

bool runningSlotReady(const esp_partition_t *running, const esp_partition_t *target)
{
    const auto *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t state;
    return running && target && target->address != running->address && boot && boot->address == running->address &&
        esp_ota_get_state_partition(running, &state) == ESP_OK && (state == ESP_OTA_IMG_VALID || state == ESP_OTA_IMG_UNDEFINED);
}

bool writeImage(HTTPClient &http, const esp_partition_t *partition, size_t size, const uint8_t expected[32],
                uint32_t epoch, FirmwareDownloadAllowed stillOwned)
{
    esp_ota_handle_t handle;
    if (esp_ota_begin(partition, size, &handle) != ESP_OK) return false;
    mbedtls_md_context_t hash;
    mbedtls_md_init(&hash);
    const auto *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    bool ok = sha256 && mbedtls_md_setup(&hash, sha256, 0) == 0 && mbedtls_md_starts(&hash) == 0;
    size_t remaining = size;
    uint8_t buffer[2048], actual[32] {};
    const uint32_t start = millis();
    uint32_t lastRead = start;
    auto *stream = http.getStreamPtr();
    while (ok && remaining && stream && stillOwned(epoch) && millis() - start < downloadTimeoutMs &&
           millis() - lastRead < downloadIdleTimeoutMs)
    {
        const int available = stream->available();
        if (available > 0)
        {
            const size_t chunk = min(min(remaining, sizeof(buffer)), static_cast<size_t>(available));
            const int bytes = stream->read(buffer, chunk);
            if (bytes <= 0 || static_cast<size_t>(bytes) > chunk) break;
            ok = mbedtls_md_update(&hash, buffer, bytes) == 0 && esp_ota_write(handle, buffer, bytes) == ESP_OK;
            remaining -= bytes;
            lastRead = millis();
        }
        else if (!http.connected()) break;
        delay(1);
    }
    ok = ok && !remaining && stillOwned(epoch);
    if (ok) {
        ledSetFirmwareStatus(FirmwareLedStatus::Verifying);
        ok = mbedtls_md_finish(&hash, actual) == 0 && memcmp(actual, expected, 32) == 0;
    }
    mbedtls_md_free(&hash);
    if (!ok) { esp_ota_abort(handle); return false; }
    return esp_ota_end(handle) == ESP_OK;
}

bool stageUpdate(const String &url, const String &token, JsonObjectConst job, const char *deviceId,
                 uint32_t epoch, const uint8_t bootstrap[32], FirmwareDownloadAllowed stillOwned)
{
    const char *id = job["id"] | "";
    const auto versionText = job["version"].as<JsonString>();
    const char *version = versionText.c_str();
    if (!version || versionText.size() != strlen(version)) return false;
    const char *digest = job["sha256"] | "";
    const uint32_t size = job["size"] | 0U;
    const JsonVariantConst mode = job["mode"];
    const auto modeText = mode.as<JsonString>();
    const char *prefix = firmwareJobPrefix(!mode.isUnbound(), modeText.c_str(), modeText.size(), version);
    uint8_t idBytes[16], expected[32];
    const auto *partition = esp_ota_get_next_update_partition(nullptr);
    const auto *running = esp_ota_get_running_partition();
    if (!runningSlotReady(running, partition) || size < 65536 || size > partition->size ||
        !pairingCrypto::decode(id, sizeof(idBytes), idBytes) || !pairingCrypto::decode(digest, sizeof(expected), expected) ||
        !prefix || !stillOwned(epoch)) return false;
    const String message = String(prefix) + model + "\n" + deviceId + "\n" + epoch + "\n" + id +
        "\n" + version + "\n" + size + "\n" + digest;
    if (!pairingCrypto::verify(bootstrap, message, job["proof"] | "")) return false;

    ledSetFirmwareStatus(FirmwareLedStatus::Downloading);
    WiFiClientSecure client;
#ifdef HYGROW_SETUP_ROOT_CA
    client.setCACert(HYGROW_SETUP_ROOT_CA);
#else
    client.setCACert(COOLIFY_ROOT_CA);
#endif
    client.setHandshakeTimeout(6);
    HTTPClient http;
    http.setConnectTimeout(5000);
    http.setTimeout(8000);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    if (!http.begin(client, url + "/image/" + id)) return false;
    http.addHeader("Authorization", "Bearer " + token);
    const bool staged = http.GET() == HTTP_CODE_OK && http.getSize() == static_cast<int>(size) &&
        writeImage(http, partition, size, expected, epoch, stillOwned);
    http.end();
    if (!staged || !stillOwned(epoch)) return false;

    UpdateMarker marker;
    marker.epoch = epoch;
    strlcpy(marker.id, id, sizeof(marker.id));
    strlcpy(marker.version, version, sizeof(marker.version));
    if (!saveMarker(marker)) return false;
    if (!stillOwned(epoch) || esp_ota_set_boot_partition(partition) != ESP_OK) { clearMarker(); return false; }
    ESP.restart();
    return true;
}
}

bool firmwareBootloaderMatches(const uint8_t expected[32], uint32_t size)
{
    constexpr uint32_t start = CONFIG_BOOTLOADER_OFFSET_IN_FLASH;
    if (size < 4096 || size > CONFIG_PARTITION_TABLE_OFFSET - start) return false;
    mbedtls_md_context_t hash;
    mbedtls_md_init(&hash);
    const auto *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    bool ok = sha256 && mbedtls_md_setup(&hash, sha256, 0) == 0 && mbedtls_md_starts(&hash) == 0;
    uint8_t chunk[512], digest[32];
    for (uint32_t offset = 0; ok && offset < size;)
    {
        const uint32_t count = min(size - offset, static_cast<uint32_t>(sizeof(chunk)));
        ok = esp_flash_read(nullptr, chunk, start + offset, count) == ESP_OK && mbedtls_md_update(&hash, chunk, count) == 0;
        offset += count;
    }
    ok = ok && mbedtls_md_finish(&hash, digest) == 0 && memcmp(digest, expected, sizeof(digest)) == 0;
    mbedtls_md_free(&hash);
    return ok;
}

bool firmwareSlotsReady()
{
    return runningSlotReady(esp_ota_get_running_partition(), esp_ota_get_next_update_partition(nullptr));
}

void firmwareTrialInit()
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY)
    {
        trialStarted = millis();
        pendingTrial = true;
        ledSetFirmwareStatus(FirmwareLedStatus::Starting);
        esp_timer_create_args_t args {};
        args.callback = [](void *) { firmwareTrialWatchdog(true); };
        args.name = "hygrow-ota";
        if (esp_timer_create(&args, &trialTimer) == ESP_OK) esp_timer_start_once(trialTimer, trialTimeoutMs * 1000ULL);
    }
    else
    {
        const auto *otherSlot = esp_ota_get_next_update_partition(nullptr);
        if (!otherSlot || esp_ota_get_state_partition(otherSlot, &state) != ESP_OK ||
            (state != ESP_OTA_IMG_INVALID && state != ESP_OTA_IMG_ABORTED)) return;

        const auto marker = loadMarker();
        if (marker.id[0] && strcmp(marker.version, HYGROW_FIRMWARE_VERSION) != 0) {
            ledSetFirmwareStatus(FirmwareLedStatus::Failed);
        }
    }
}

void firmwareTrialWatchdog(bool bootFailed)
{
    if (pendingTrial && (bootFailed || millis() - trialStarted >= trialTimeoutMs) && pendingTrial.exchange(false))
    {
        esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP.restart();
    }
}

void firmwareTrialHealthy()
{
    if (!pendingTrial) return;
    const auto marker = loadMarker();
    if (marker.id[0] && strcmp(marker.version, HYGROW_FIRMWARE_VERSION) != 0)
    {
        firmwareTrialWatchdog(true);
        return;
    }
    if (!pendingTrial.exchange(false)) return;
    if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) pendingTrial = true;
    else {
        if (trialTimer) esp_timer_stop(trialTimer);
        ledSetFirmwareStatus(FirmwareLedStatus::Succeeded);
    }
}

void pollFirmwareUpdate(const String &apiBase, const char *deviceId, uint32_t epoch, const uint8_t bootstrap[32],
                        const String &token, FirmwarePost post, FirmwareDownloadAllowed stillOwned)
{
    if (pendingTrial || !stillOwned(epoch) || (lastPoll && millis() - lastPoll < pollIntervalMs)) return;
    lastPoll = millis();
    if (!firmwareSlotsReady()) return;
    const auto marker = loadMarker();
    JsonDocument request;
    request["model"] = model;
    request["version"] = HYGROW_FIRMWARE_VERSION;
    request["restoreSupported"] = true;
    if (marker.id[0] && marker.epoch == epoch)
    {
        request["jobId"] = marker.id;
        request["result"] = strcmp(marker.version, HYGROW_FIRMWARE_VERSION) == 0 ? "installed" : "rolled_back";
    }
    String payload, reply;
    serializeJson(request, payload);
    if (post(apiBase + "/poll", payload, reply, token) != HTTP_CODE_OK) return;
    JsonDocument result;
    if (reply.length() > 2048 || deserializeJson(result, reply, DeserializationOption::NestingLimit(4))) return;
    if (marker.id[0]) clearMarker();
    const auto job = result["job"].as<JsonObjectConst>();
    if (job.isNull() || stageUpdate(apiBase, token, job, deviceId, epoch, bootstrap, stillOwned)) return;

    ledSetFirmwareStatus(FirmwareLedStatus::Failed);
    request["jobId"] = job["id"];
    request["result"] = "failed";
    payload = "";
    serializeJson(request, payload);
    post(apiBase + "/poll", payload, reply, token);
}
