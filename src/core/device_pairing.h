#pragma once

#include <Arduino.h>

class AsyncWebServer;

bool pairingEnabled();
void pairingInit(AsyncWebServer &server);
void pairingNetworkLoop();
bool pairingCloudWork();
void pairingRequestWindow();
void pairingRequestReset();
bool pairingClearOwnership();
bool pairingCloudReady();
uint32_t pairingCloudLastOk();
const char *pairingNetworkStatus();
const char *pairingDeviceId();
