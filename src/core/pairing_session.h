#pragma once

#include <ArduinoJson.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace pairingSession {
// AES-GCM hex doubles each plaintext byte, plus 90 bytes of envelope.
// Keep complete replies within one 512-byte GATT characteristic value.
constexpr size_t maxPayload = 210;

inline bool accept(JsonObjectConst request, const char *challenge, uint32_t previous)
{
    return challenge && *challenge && request["challenge"] == challenge &&
        request["seq"].is<uint32_t>() && request["seq"].as<uint32_t>() > previous &&
        request["command"].is<const char *>();
}

struct Network {
    char ssid[33];
    int rssi;
    bool secure;
};

inline void addNetwork(std::vector<Network> &results, const char *ssid, int rssi, bool secure)
{
    if (!ssid || !*ssid || strlen(ssid) > 32) return;
    // Only accept complete, printable UTF-8 names. A malformed nearby AP
    // must not break the JSON response for all the other networks.
    for (auto p = reinterpret_cast<const unsigned char *>(ssid); *p; ++p)
    {
        if (*p < 0x20) return;
        if (*p < 0x80) continue;
        if (*p < 0xc2 || *p > 0xf4 || (*p == 0xe0 && p[1] < 0xa0) ||
            (*p == 0xed && p[1] >= 0xa0) || (*p == 0xf0 && p[1] < 0x90) ||
            (*p == 0xf4 && p[1] >= 0x90)) return;
        for (int n = *p < 0xe0 ? 1 : *p < 0xf0 ? 2 : 3; n; --n)
            if ((*++p & 0xc0) != 0x80) return;
    }
    for (auto &item : results)
    {
        if (strcmp(item.ssid, ssid)) continue;
        // Never silently downgrade a protected SSID to an open one.
        if ((secure && !item.secure) || (secure == item.secure && rssi > item.rssi))
        {
            item.rssi = rssi;
            item.secure = secure;
        }
        return;
    }
    Network entry{};
    memcpy(entry.ssid, ssid, strlen(ssid) + 1);
    entry.rssi = rssi;
    entry.secure = secure;
    results.push_back(entry);
}

inline void writePage(JsonDocument &reply, const std::vector<Network> &results, size_t offset)
{
    JsonArray networks = reply["networks"].to<JsonArray>();
    reply["next"] = nullptr;
    for (size_t i = offset; i < results.size(); ++i)
    {
        JsonObject item = networks.add<JsonObject>();
        item["ssid"] = results[i].ssid;
        item["rssi"] = results[i].rssi;
        item["secure"] = results[i].secure;
        if (i + 1 < results.size()) reply["next"] = i + 1;
        else reply["next"] = nullptr;
        // A heavily escaped name may need the optional idle scan flag's space.
        if (networks.size() == 1 && measureJson(reply) > maxPayload)
            reply.remove("scanning");
        if (measureJson(reply) > maxPayload)
        {
            networks.remove(networks.size() - 1);
            if (networks.size()) { reply["next"] = i; return; }
        }
    }
}
}
