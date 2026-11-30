#include "pairing_outbox.h"
#include <LittleFS.h>
#include <cstring>

namespace {
constexpr char filePath[] = "/_hygrow_owner_buffer.bin";
constexpr char statePath[] = "/_hygrow_owner_buffer.idx";
constexpr char nextStatePath[] = "/_hygrow_owner_buffer.tmp";
constexpr uint32_t format = 0x48594f31;
// One saved reading per minute, up to the most recent 24 hours.
constexpr uint32_t capacity = 1440;
constexpr uint64_t minuteMs = 60000;

struct Record {
    uint32_t formatId;
    uint32_t epoch;
    uint32_t index;
    uint32_t checksum;
    SavedTelemetry reading;
};

struct Cursor {
    uint32_t formatId = format;
    uint32_t epoch = 0;
    uint32_t head = 0;
    uint32_t tail = 0;
    uint64_t latestBucket = 0;
};

Cursor s_cursor;
bool s_opened = false;
uint64_t s_nextUntimedMinute = 0;

bool resolveCaptureTime(SavedTelemetry &reading, const TelemetryClockAnchor &anchor)
{
    if (reading.capturedAt) return true;
    if (!anchor.bootId[0] ||
        strncmp(reading.snapshot.bootId, anchor.bootId, sizeof(anchor.bootId)) != 0 ||
        reading.snapshot.sampledUptimeMs > anchor.uptimeMs) return false;
    const uint64_t age = anchor.uptimeMs - reading.snapshot.sampledUptimeMs;
    if (age >= anchor.wallTimeMs) return false;
    reading.capturedAt = anchor.wallTimeMs - age;
    return true;
}

uint32_t checksum(const void *record, size_t size)
{
    auto *bytes = static_cast<const uint8_t *>(record);
    uint32_t result = 2166136261u;
    for (size_t i = 0; i < size; ++i) result = (result ^ bytes[i]) * 16777619u;
    return result;
}

bool save(const Cursor &cursor)
{
    auto file = LittleFS.open(nextStatePath, FILE_WRITE);
    if (!file) return false;
    const bool wrote = file.write(reinterpret_cast<const uint8_t *>(&cursor), sizeof(cursor)) == sizeof(cursor);
    file.close();
    if (!wrote || !LittleFS.rename(nextStatePath, statePath)) return false;
    s_cursor = cursor;
    return true;
}

uint32_t position(uint32_t index)
{
    return (index % capacity) * sizeof(Record);
}
}

void selectTelemetryOutbox(uint32_t ownershipEpoch)
{
    if (s_opened && s_cursor.epoch == ownershipEpoch) return;
    s_opened = true;
    s_nextUntimedMinute = 0;
    Cursor saved;
    auto file = LittleFS.open(statePath, FILE_READ);
    const bool restored = file && file.read(reinterpret_cast<uint8_t *>(&saved), sizeof(saved)) == sizeof(saved) &&
        saved.formatId == format && saved.epoch == ownershipEpoch && saved.tail - saved.head <= capacity;
    if (file) file.close();
    if (restored)
    {
        s_cursor = saved;
        return;
    }
    LittleFS.remove(filePath);
    LittleFS.remove(statePath);
    LittleFS.remove(nextStatePath);
    s_cursor = Cursor{};
    s_cursor.epoch = ownershipEpoch;
}

bool bufferTelemetry(const SavedTelemetry &reading)
{
    const bool timed = reading.capturedAt != 0;
    const uint64_t bucket = (timed ? reading.capturedAt : reading.snapshot.sampledUptimeMs) / minuteMs;
    if (!s_cursor.epoch || (timed && bucket <= s_cursor.latestBucket) ||
        (!timed && (!reading.snapshot.bootId[0] || bucket < s_nextUntimedMinute))) return false;
    Record record{};
    record.formatId = format;
    record.epoch = s_cursor.epoch;
    record.index = s_cursor.tail;
    record.reading = reading;
    record.checksum = checksum(&record.reading, sizeof(record.reading));
    auto file = LittleFS.open(filePath, LittleFS.exists(filePath) ? "r+" : FILE_WRITE);
    if (!file) return false;
    const bool wrote = file.seek(position(record.index), SeekSet) &&
        file.write(reinterpret_cast<const uint8_t *>(&record), sizeof(record)) == sizeof(record);
    file.close();
    if (!wrote) return false;
    Cursor next = s_cursor;
    if (next.tail - next.head == capacity) ++next.head;
    ++next.tail;
    if (timed) next.latestBucket = bucket;
    if (!save(next)) return false;
    if (!timed) s_nextUntimedMinute = bucket + 1;
    return true;
}

bool peekTelemetryOutbox(SavedTelemetry &reading, const TelemetryClockAnchor &anchor)
{
    if (s_cursor.head == s_cursor.tail) return false;
    Cursor next = s_cursor;
    auto file = LittleFS.open(filePath, FILE_READ);
    bool found = false;
    while (next.head != next.tail)
    {
        Record record{};
        const bool valid = file && file.seek(position(next.head), SeekSet) &&
            file.read(reinterpret_cast<uint8_t *>(&record), sizeof(record)) == sizeof(record) &&
            record.formatId == format && record.epoch == next.epoch && record.index == next.head &&
            record.checksum == checksum(&record.reading, sizeof(record.reading));
        if (valid && !record.reading.capturedAt && !anchor.wallTimeMs) break;
        if (valid && resolveCaptureTime(record.reading, anchor))
        {
            reading = record.reading;
            found = true;
            break;
        }
        // Skip damaged writes and untimed readings from a boot we cannot date.
        ++next.head;
    }
    if (file) file.close();
    if (next.head != s_cursor.head && !save(next)) return false;
    return found;
}

void removeTelemetryOutboxEntry()
{
    if (s_cursor.head == s_cursor.tail) return;
    Cursor next = s_cursor;
    ++next.head;
    save(next);
}
