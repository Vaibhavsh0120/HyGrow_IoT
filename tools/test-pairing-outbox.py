"""Exercise the firmware outbox without a board or flash filesystem."""
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parent.parent

FILESYSTEM = r"""
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

constexpr auto FILE_READ = "r";
constexpr auto FILE_WRITE = "w";
constexpr int SeekSet = 0;

struct File {
    std::vector<uint8_t> *data = nullptr;
    size_t offset = 0;
    explicit operator bool() const { return data != nullptr; }
    bool seek(size_t position, int) { offset = position; return true; }
    void close() {}
    size_t read(uint8_t *out, size_t count) {
        if (!data || offset + count > data->size()) return 0;
        memcpy(out, data->data() + offset, count);
        offset += count;
        return count;
    }
    size_t write(const uint8_t *source, size_t count) {
        if (!data) return 0;
        if (offset + count > data->size()) data->resize(offset + count);
        memcpy(data->data() + offset, source, count);
        offset += count;
        return count;
    }
};

inline struct {
    std::map<std::string, std::vector<uint8_t>> files;
    bool exists(const char *path) { return files.count(path) == 1; }
    File open(const char *path, const char *mode) {
        if (strcmp(mode, FILE_WRITE) == 0) files[path].clear();
        return exists(path) ? File{&files.at(path)} : File{};
    }
    bool rename(const char *source, const char *destination) {
        if (!exists(source)) return false;
        files[destination] = files[source];
        files.erase(source);
        return true;
    }
    void remove(const char *path) { files.erase(path); }
} LittleFS;
"""

CHECK = r"""
#include "pairing_outbox.h"
#include <cassert>
#include <cstring>

SavedTelemetry sample(const char *boot, uint64_t uptime, uint64_t capturedAt = 0)
{
    SavedTelemetry reading{capturedAt, uptime + 1000, {}};
    reading.snapshot.sampledUptimeMs = uptime;
    strcpy(reading.snapshot.bootId, boot);
    return reading;
}

int main()
{
    constexpr uint64_t wall = 1700001000000;
    selectTelemetryOutbox(12);
    assert(bufferTelemetry(sample("timed", 2000, wall - 300000)));
    assert(bufferTelemetry(sample("old-boot", 1000)));
    assert(!bufferTelemetry(sample("old-boot", 5000)));
    assert(bufferTelemetry(sample("this-boot", 61000)));
    assert(bufferTelemetry(sample("this-boot", 121000)));
    assert(bufferTelemetry(sample("this-boot", 181000, wall + 10000)));

    SavedTelemetry reading{};
    assert(peekTelemetryOutbox(reading, {}));
    assert(reading.capturedAt == wall - 300000);
    removeTelemetryOutboxEntry();
    assert(!peekTelemetryOutbox(reading, {}));

    const TelemetryClockAnchor anchor{wall, 120000, "this-boot"};
    assert(peekTelemetryOutbox(reading, anchor));
    assert(reading.capturedAt == wall - 59000);
    assert(reading.recordedUptime == 62000);
    assert(peekTelemetryOutbox(reading, anchor));
    assert(reading.capturedAt == wall - 59000);
    removeTelemetryOutboxEntry();
    assert(peekTelemetryOutbox(reading, anchor));
    assert(reading.capturedAt == wall + 10000);

    selectTelemetryOutbox(13);
    assert(!peekTelemetryOutbox(reading, anchor));
    assert(bufferTelemetry(sample("this-boot", 1000)));
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="hygrow-pairing-outbox-") as directory:
        work = Path(directory)
        for name in ("pairing_outbox.cpp", "pairing_outbox.h"):
            shutil.copyfile(ROOT / "src" / "core" / name, work / name)
        (work / "LittleFS.h").write_text(FILESYSTEM, encoding="utf-8")
        (work / "telemetry.h").write_text(
            "#pragma once\n#include <cstdint>\n"
            "struct TelemetrySnapshot { char bootId[17]; uint64_t sampledUptimeMs; };\n",
            encoding="utf-8",
        )
        (work / "check.cpp").write_text(CHECK, encoding="utf-8")
        exe = work / "check.exe"
        subprocess.run(
            ["g++", "-std=c++17", "-Wall", "-Werror", "-I", str(work),
             str(work / "pairing_outbox.cpp"), str(work / "check.cpp"), "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    print("Pairing outbox preserves timed samples and resolves current-boot offline history.")


if __name__ == "__main__":
    main()
