#pragma once

#include <ArduinoJson.h>

enum class PairingWifiChoice { NewNetwork, SavedNetwork, Invalid, NoSavedNetwork };

inline PairingWifiChoice pairingWifiChoice(JsonObjectConst options, bool hasSavedWifi)
{
    const auto saved = options["useSavedWifi"];
    if (saved.isUnbound()) return PairingWifiChoice::NewNetwork;
    if (!saved.is<bool>() || !saved.as<bool>() || !options["ssid"].isUnbound() || !options["password"].isUnbound()) {
        return PairingWifiChoice::Invalid;
    }
    return hasSavedWifi ? PairingWifiChoice::SavedNetwork : PairingWifiChoice::NoSavedNetwork;
}
