#pragma once

#include <algorithm>
#include <cctype>
#include <string>

namespace webDoctorAccess {

inline bool allowWebSocket(std::string host, const char *origin, const char *localAddress, const char *deviceId)
{
    const auto lowercase = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) { return std::tolower(ch); });
        return value;
    };

    host = lowercase(host);
    if (host.size() > 3 && host.compare(host.size() - 3, 3, ":80") == 0)
        host.resize(host.size() - 3);

    // A matching Origin is insufficient on its own: a public DNS name could
    // resolve to the board's address. Accept only the board's actual addresses.
    const std::string id = lowercase(deviceId);
    const bool localHost = host == localAddress && host != "0.0.0.0";
    const bool boardName = id.size() == 18 && (host == id + ".local" || host == "hygrow-" + id.substr(14) + ".local");
    if (host.empty() || (!localHost && !boardName)) return false;

    if (!origin) return true; // Direct diagnostic clients do not send a browser Origin.
    const std::string expected = "http://" + host;
    const std::string actual = lowercase(origin);
    return actual == expected || actual == expected + ":80";
}

}
