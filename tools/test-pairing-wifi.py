"""Check new and saved network choices in the encrypted pairing payload."""
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parent.parent
CHECK = r'''
#include "pairing_wifi.h"
#include <cassert>

PairingWifiChoice read(const char *payload, bool saved)
{
    JsonDocument data;
    assert(!deserializeJson(data, payload));
    return pairingWifiChoice(data.as<JsonObjectConst>(), saved);
}

int main()
{
    using Choice = PairingWifiChoice;
    assert(read(R"({"ssid":"new-net","password":"","adminPassword":"pass"})", false) == Choice::NewNetwork);
    assert(read(R"({"useSavedWifi":true,"adminPassword":"pass"})", true) == Choice::SavedNetwork);
    assert(read(R"({"useSavedWifi":true,"adminPassword":"pass"})", false) == Choice::NoSavedNetwork);
    assert(read(R"({"useSavedWifi":true,"ssid":"new-net"})", true) == Choice::Invalid);
    assert(read(R"({"useSavedWifi":true,"password":null})", true) == Choice::Invalid);
    assert(read(R"({"useSavedWifi":"true"})", true) == Choice::Invalid);
    assert(read(R"({"useSavedWifi":false})", true) == Choice::Invalid);
}
'''

with tempfile.TemporaryDirectory() as folder:
    source = Path(folder) / "test.cpp"
    binary = Path(folder) / "test.exe"
    source.write_text(CHECK, encoding="utf-8")
    subprocess.run([shutil.which("g++"), "-std=c++17", "-I", str(ROOT / "src/core"), "-I",
                    str(ROOT / ".pio/libdeps/esp32-s3-n16r8/ArduinoJson/src"), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
    print("Saved and new pairing networks are accepted only with unambiguous options.")
