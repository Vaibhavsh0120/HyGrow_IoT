"""Check the Web Doctor upgrade policy without joining a network."""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

source = r'''
#include "src/core/web_doctor_origin.h"
#include <cassert>

int main() {
    using webDoctorAccess::allowWebSocket;
    const char *ip = "192.168.4.1";
    const char *id = "esp32-aabbccdd1234";
    assert(allowWebSocket(ip, "http://192.168.4.1", ip, id));
    assert(allowWebSocket("192.168.4.1:80", "http://192.168.4.1", ip, id));
    assert(allowWebSocket("HyGrow-1234.local", "http://hygrow-1234.local", ip, id));
    assert(allowWebSocket("esp32-aabbccdd1234.local", "http://esp32-aabbccdd1234.local", ip, id));
    assert(allowWebSocket(ip, nullptr, ip, id));
    assert(!allowWebSocket(ip, "https://hygrow.example", ip, id));
    assert(!allowWebSocket(ip, "http://192.168.4.1:8080", ip, id));
    assert(!allowWebSocket(ip, "null", ip, id));
    assert(!allowWebSocket(ip, "", ip, id));
    assert(!allowWebSocket("192.168.4.2", "http://192.168.4.2", ip, id));
    assert(!allowWebSocket("hygrow-5678.local", "http://hygrow-5678.local", ip, id));
    assert(!allowWebSocket("esp32-aabbccdd1234.local", "http://hygrow-1234.local", ip, id));
    assert(!allowWebSocket("elsewhere.example", "http://elsewhere.example", ip, id));
    assert(!allowWebSocket("elsewhere.example", nullptr, ip, id));
    assert(!allowWebSocket("", nullptr, ip, id));
}
'''

with tempfile.TemporaryDirectory(prefix='hygrow-web-origin-') as directory:
    root = Path(directory)
    code = root / 'test.cpp'
    binary = root / 'test.exe'
    code.write_text(source, encoding='utf-8')
    subprocess.run([shutil.which('g++'), '-std=c++11', '-I', str(ROOT), str(code), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

print('Web Doctor only accepts its own board-local addresses and matching browser origins.')
