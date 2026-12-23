#pragma once

#include <Arduino.h>

class AsyncWebServer;

bool pairingEnabled();
bool pairingHasOwner();
void pairingInit(AsyncWebServer &server);
void pairingNetworkLoop();
void pairingCloudWork();
bool pairingWindowOpen();
void pairingRequestWindow(bool open);
void pairingRequestReset();
bool pairingClearOwnership();
const char *pairingCloudLastError();
uint32_t pairingCloudLastOk();
const char *pairingNetworkStatus();
const char *pairingDeviceId();
