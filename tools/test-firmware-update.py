"""Exercise inactive-slot writes with an interrupted or corrupt download."""
from pathlib import Path
import shutil
import subprocess
import tempfile


stubs = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>
#define HYGROW_FIRMWARE_VERSION "3.2.10"
using std::min;
constexpr uint32_t downloadTimeoutMs = 90, downloadIdleTimeoutMs = 8;
constexpr uint32_t CONFIG_BOOTLOADER_OFFSET_IN_FLASH = 0, CONFIG_PARTITION_TABLE_OFFSET = 0x8000;
constexpr int ESP_OK = 0, MBEDTLS_MD_SHA256 = 0;
using esp_ota_handle_t = int;
struct esp_partition_t {};
using FirmwareDownloadAllowed = bool (*)(uint32_t);
static unsigned clockMs, aborted, completed;
static unsigned verificationSignals;
static bool denied, writeFails;
static std::vector<uint8_t> flashed;
static std::vector<uint8_t> bootloader(5000, 0xE9);
uint32_t millis() { return clockMs; }
void delay(unsigned ms) { clockMs += ms; }
bool stillOwned(uint32_t epoch) { return epoch == 7 && !(denied && flashed.size() >= 100); }
enum class FirmwareLedStatus { Verifying };
void ledSetFirmwareStatus(FirmwareLedStatus) { ++verificationSignals; }

struct HTTPClient {
    std::vector<uint8_t> payload;
    size_t offset = 0;
    bool stalled = false;
    bool slow = false;
    HTTPClient *getStreamPtr() { return this; }
    bool connected() const { return stalled || offset < payload.size(); }
    int available() const {
        if (stalled || offset == payload.size() || (slow && clockMs % 3)) return 0;
        return static_cast<int>(slow ? 1 : min(static_cast<size_t>(100), payload.size() - offset));
    }
    int read(uint8_t *buffer, size_t size) {
        assert(size <= static_cast<size_t>(available()));
        memcpy(buffer, payload.data() + offset, size);
        offset += size;
        return static_cast<int>(size);
    }
};

int esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *handle) {
    *handle = 1;
    flashed.clear();
    return ESP_OK;
}
int esp_ota_write(esp_ota_handle_t, const uint8_t *bytes, size_t size) {
    if (writeFails) return -1;
    flashed.insert(flashed.end(), bytes, bytes + size);
    return ESP_OK;
}
void esp_ota_abort(esp_ota_handle_t) { ++aborted; }
int esp_ota_end(esp_ota_handle_t) { ++completed; return ESP_OK; }
int esp_flash_read(void *, void *buffer, uint32_t offset, uint32_t size) {
    if (offset + size > bootloader.size()) return -1;
    memcpy(buffer, bootloader.data() + offset, size);
    return ESP_OK;
}

// The ESP build uses mbedTLS SHA-256. This deterministic stand-in checks that
// every written byte contributes to the final comparison in the host fixture.
struct mbedtls_md_context_t { unsigned sum = 0; };
void mbedtls_md_init(mbedtls_md_context_t *) {}
void mbedtls_md_free(mbedtls_md_context_t *) {}
const int *mbedtls_md_info_from_type(int) { static int sha; return &sha; }
int mbedtls_md_setup(mbedtls_md_context_t *, const int *, int) { return ESP_OK; }
int mbedtls_md_starts(mbedtls_md_context_t *) { return ESP_OK; }
int mbedtls_md_update(mbedtls_md_context_t *hash, const uint8_t *bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) hash->sum = 31 * hash->sum + bytes[i];
    return ESP_OK;
}
int mbedtls_md_finish(mbedtls_md_context_t *hash, uint8_t *digest) {
    memset(digest, 0, 32);
    memcpy(digest, &hash->sum, sizeof(hash->sum));
    return ESP_OK;
}
'''

cases = r'''
int main() {
    auto expectPrefix = [](const char *prefix, const char *expected) {
        assert(prefix && strcmp(prefix, expected) == 0);
    };
    expectPrefix(firmwareJobPrefix(false, nullptr, 0, "3.2.11"), "hygrow-ota-v1\n");
    expectPrefix(firmwareJobPrefix(false, nullptr, 0, "3.10.0"), "hygrow-ota-v1\n");
    expectPrefix(firmwareJobPrefix(true, "restore", 7, "3.2.8"), "hygrow-ota-restore-v1\n");
    expectPrefix(firmwareJobPrefix(true, "restore", 7, "3.2.9"), "hygrow-ota-restore-v1\n");

    // Removing or adding a mode cannot move an offer into the other signed domain.
    assert(!firmwareJobPrefix(false, nullptr, 0, "3.2.9"));
    assert(!firmwareJobPrefix(true, "restore", 7, "3.2.11"));
    assert(!firmwareJobPrefix(false, nullptr, 0, "3.2.10"));
    assert(!firmwareJobPrefix(true, "restore", 7, "3.2.10"));
    assert(!firmwareJobPrefix(true, "restore", 7, "3.2.7"));
    assert(!firmwareJobPrefix(true, "restore", 7, "3.2.9-beta"));
    assert(!firmwareJobPrefix(false, nullptr, 0, "30000.2.8"));
    assert(!firmwareJobPrefix(true, "upgrade", 7, "3.2.11"));
    assert(!firmwareJobPrefix(true, "", 0, "3.2.11"));
    assert(!firmwareJobPrefix(true, nullptr, 0, "3.2.11"));
    constexpr char suffixedMode[] = "restore\0extra";
    assert(!firmwareJobPrefix(true, suffixedMode, sizeof(suffixedMode) - 1, "3.2.9"));
    esp_partition_t target;
    const std::vector<uint8_t> payload(260, 0xE9);
    std::array<uint8_t, 32> expected;
    mbedtls_md_context_t hash;
    mbedtls_md_update(&hash, payload.data(), payload.size());
    mbedtls_md_finish(&hash, expected.data());
    auto transfer = [&](HTTPClient client) {
        clockMs = aborted = completed = verificationSignals = 0;
        return writeImage(client, &target, payload.size(), expected.data(), 7, stillOwned);
    };

    assert(transfer({payload}) && completed == 1 && aborted == 0 && flashed == payload && verificationSignals == 1);
    auto wrongImage = payload;
    wrongImage.back() = 0;
    assert(!transfer({wrongImage}) && completed == 0 && aborted == 1 && verificationSignals == 1);
    auto truncated = payload;
    truncated.pop_back();
    assert(!transfer({truncated}) && completed == 0 && aborted == 1 && verificationSignals == 0);
    assert(!transfer({payload, 0, true}) && clockMs == downloadIdleTimeoutMs && aborted == 1);
    assert(!transfer({payload, 0, false, true}) && clockMs == downloadTimeoutMs && aborted == 1);
    denied = true;
    assert(!transfer({payload}) && completed == 0 && aborted == 1 && flashed.size() == 100);
    denied = false;
    writeFails = true;
    assert(!transfer({payload}) && completed == 0 && aborted == 1 && flashed.empty());
    mbedtls_md_context_t bootHash;
    mbedtls_md_update(&bootHash, bootloader.data(), bootloader.size());
    mbedtls_md_finish(&bootHash, expected.data());
    assert(firmwareBootloaderMatches(expected.data(), bootloader.size()));
    assert(!firmwareBootloaderMatches(expected.data(), 0));
    assert(!firmwareBootloaderMatches(expected.data(), 0x8001));
    assert(!firmwareBootloaderMatches(expected.data(), bootloader.size() + 1));
    bootloader.back() ^= 1;
    assert(!firmwareBootloaderMatches(expected.data(), bootloader.size()));
    std::cout << "OTA signing domains, compatible versions, transfer aborts, and bootloader identity passed.\n";
}
'''


def main():
    root = Path(__file__).resolve().parent.parent
    source = (root / "src/core/firmware_update.cpp").read_text(encoding="utf-8")
    versions = source[source.index("bool versionParts("):source.index("bool runningSlotReady(")]
    writer = source[source.index("bool writeImage("):source.index("bool stageUpdate(")]
    bootloader_check = source[source.index("bool firmwareBootloaderMatches("):source.index("bool firmwareSlotsReady(")]
    compiler = shutil.which("g++")
    if not compiler:
        raise SystemExit("Install g++ to run firmware update checks.")
    with tempfile.TemporaryDirectory(prefix="hygrow-firmware-update-") as directory:
        work = Path(directory)
        test = work / "test.cpp"
        test.write_text(stubs + versions + writer + bootloader_check + cases, encoding="utf-8")
        executable = work / "test.exe"
        subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", str(test), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
