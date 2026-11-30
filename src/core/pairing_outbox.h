#pragma once

#include "telemetry.h"

struct SavedTelemetry {
    uint64_t capturedAt; // Zero while this boot is waiting for its first clock sync.
    uint64_t recordedUptime;
    TelemetrySnapshot snapshot;
};

struct TelemetryClockAnchor {
    uint64_t wallTimeMs = 0;
    uint64_t uptimeMs = 0;
    char bootId[17] {};
};

// Calls belong to the cloud worker. Entries are isolated by ownership version.
void selectTelemetryOutbox(uint32_t ownershipEpoch);
bool bufferTelemetry(const SavedTelemetry &reading);
bool peekTelemetryOutbox(SavedTelemetry &reading, const TelemetryClockAnchor &anchor);
void removeTelemetryOutboxEntry();
