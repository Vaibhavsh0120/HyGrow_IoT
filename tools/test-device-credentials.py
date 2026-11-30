"""Exercise direct backend token parsing without ESP32 hardware."""
from pathlib import Path
import shutil
import subprocess
import tempfile


root = Path(__file__).resolve().parent.parent
source = (root / "src/core/device_pairing.cpp").read_text(encoding="utf-8")
token_type = source[source.index("struct CloudAccessToken"):source.index("enum class JoinState")]
parsers = source[source.index("bool setAccessToken"):source.index("bool parseFirebaseToken")]
renewal = source[source.index("bool renewBackendToken"):source.index("bool renewFirebaseToken")]
fixture = r'''
#include <ArduinoJson.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
using String = std::string;
uint32_t millis() { return 1200; }
static uint64_t wallClock = 1796040000123;
uint64_t epochMs() { return wallClock; }
struct Credentials { uint32_t ownershipEpoch = 17; };
constexpr char s_deviceId[] = "esp32-aabbccddeeff";
uint8_t s_bootstrap[32] {};
String signedInput;
namespace pairingCrypto {
String sign(const uint8_t *, const String &message) {
    signedInput = message;
    return String(64, 'a');
}
}
String requestPath, requestBody, serverReply;
int serverCode = 200;
String api(const char *path) { return String("/api/device-setup/") + path; }
String jsonString(const JsonDocument &doc) { String out; serializeJson(doc, out); return out; }
int post(const String &path, const String &body, String &reply) {
    requestPath = path;
    requestBody = body;
    reply = serverReply;
    return serverCode;
}
''' + token_type + parsers + renewal + r'''
void require(bool passed, const char *message) {
    if (!passed) { std::cerr << message << '\n'; std::exit(1); }
}

int main() {
    JsonDocument response;
    const auto signature = std::string(43, 'a');
    const auto bearer = "hgd1.yA-E_." + signature;
    response["backendToken"] = bearer;
    response["expiresIn"] = 900;
    CloudAccessToken token;
    auto parse = [&] { return parseBackendToken(response.as<JsonVariantConst>(), token); };
    require(parse() && token.value == bearer, "a valid backend bearer must be accepted");
    require(token.refreshedAt == 1200 && token.ttlMs == 870000, "renew before expiry using monotonic time");

    for (int invalid : {-1, 59, 3601}) {
        response["expiresIn"] = invalid;
        require(!parse(), "reject a token outside lifetime bounds");
    }
    response["expiresIn"] = "900";
    require(!parse(), "require integer seconds for direct credentials");
    response["expiresIn"] = 900;

    for (const auto &invalid : { "hgd0.yA." + signature, "hgd1.." + signature,
        "hgd1.yA=." + signature, "hgd1.yA." + signature + ".suffix",
        "hgd1.yA." + signature + "\r\n", "hgd1.yA." + signature.substr(1),
        "hgd1." + std::string(1025, 'a') + "." + signature }) {
        response["backendToken"] = invalid;
        require(!parse(), "reject malformed bearer tokens before adding an HTTP header");
    }
    require(token.value == bearer, "invalid tokens cannot overwrite the last valid result");

    response["backendToken"] = bearer;
    serverReply = jsonString(response);
    CloudAccessToken renewed;
    require(renewBackendToken(Credentials{}, renewed) && renewed.value == bearer, "renew a valid backend token");
    require(requestPath == "/api/device-setup/token", "renew using the HyGrow backend");
    require(signedInput == "token-v1\nesp32-aabbccddeeff\n17\n1796040000123", "sign the exact renewal challenge");
    JsonDocument request;
    require(!deserializeJson(request, requestBody) && request["timestamp"].is<uint64_t>() &&
        request["timestamp"].as<uint64_t>() == wallClock, "send UTC milliseconds as a full-width integer");
    require(request["deviceId"] == s_deviceId && request["ownershipEpoch"] == 17 &&
        request["proof"] == String(64, 'a'), "send the signed device and epoch");
    serverCode = 401;
    require(!renewBackendToken(Credentials{}, renewed), "reject an unsuccessful renewal");
    requestPath.clear();
    wallClock = 0;
    require(!renewBackendToken(Credentials{}, renewed) && requestPath.empty(), "wait to renew until the clock is set");
    std::cout << "Direct backend credential validation and renewal passed.\n";
}
'''

compiler = shutil.which("g++")
if not compiler:
    raise SystemExit("Install g++ to run firmware credential checks.")
with tempfile.TemporaryDirectory(prefix="hygrow-device-credentials-") as directory:
    work = Path(directory)
    test = work / "test.cpp"
    test.write_text(fixture, encoding="utf-8")
    executable = work / "test.exe"
    subprocess.run([
        compiler, "-std=c++17", "-Wall", "-Wextra", "-I",
        str(root / ".pio/libdeps/esp32-s3-n16r8/ArduinoJson/src"),
        str(test), "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
