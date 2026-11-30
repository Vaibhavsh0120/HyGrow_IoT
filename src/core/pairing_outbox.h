#pragma once

#include "telemetry.h"

struct SavedTelemetry {
    uint64_t capturedAt;
    uint64_t recordedUptime;
    TelemetrySnapshot snapshot;
};

// Calls belong to the cloud worker. Entries are isolated by ownership version.
void selectTelemetryOutbox(uint32_t ownershipEpoch);
bool bufferTelemetry(const SavedTelemetry &reading);
bool peekTelemetryOutbox(SavedTelemetry &reading);
void removeTelemetryOutboxEntry();
