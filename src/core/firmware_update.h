#pragma once

#include <Arduino.h>

void firmwareTrialInit();
void firmwareTrialWatchdog(bool bootFailed = false);
void firmwareTrialHealthy();
bool firmwareBootloaderMatches(const uint8_t expected[32], uint32_t size);
bool firmwareSlotsReady();

using FirmwarePost = int (*)(const String &, const String &, String &, const String &);
using FirmwareDownloadAllowed = bool (*)(uint32_t);
void pollFirmwareUpdate(const String &apiBase, const char *deviceId, uint32_t epoch, const uint8_t bootstrap[32],
                        const String &token, FirmwarePost post, FirmwareDownloadAllowed stillOwned);
