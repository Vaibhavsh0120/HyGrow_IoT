#include "pairing_outbox.h"
#include <LittleFS.h>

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
    const uint64_t bucket = reading.capturedAt / minuteMs;
    if (!s_cursor.epoch || !bucket || bucket <= s_cursor.latestBucket) return false;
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
    next.latestBucket = bucket;
    return save(next);
}

bool peekTelemetryOutbox(SavedTelemetry &reading)
{
    while (s_cursor.head != s_cursor.tail)
    {
        Record record{};
        auto file = LittleFS.open(filePath, FILE_READ);
        const bool valid = file && file.seek(position(s_cursor.head), SeekSet) &&
            file.read(reinterpret_cast<uint8_t *>(&record), sizeof(record)) == sizeof(record) &&
            record.formatId == format && record.epoch == s_cursor.epoch && record.index == s_cursor.head &&
            record.checksum == checksum(&record.reading, sizeof(record.reading));
        if (file) file.close();
        if (valid)
        {
            reading = record.reading;
            return true;
        }
        // A failed or interrupted file write cannot hold up later readings.
        Cursor skipped = s_cursor;
        ++skipped.head;
        if (!save(skipped)) break;
    }
    return false;
}

void removeTelemetryOutboxEntry()
{
    if (s_cursor.head == s_cursor.tail) return;
    Cursor next = s_cursor;
    ++next.head;
    save(next);
}
