"""Exercise the paired cloud worker with simulated RTOS scheduling."""
from pathlib import Path
import shutil
import subprocess
import tempfile


ARDUINO = r"""
#pragma once
#include <cstdint>
using TaskHandle_t = void*;
constexpr int pdPASS = 1, pdTRUE = 1;
constexpr uint32_t portMAX_DELAY = 0xffffffff;
struct WorkerIdle {};
extern void (*workerTask)(void*);
extern unsigned notifications, starts;
extern bool allowStart;
inline int xTaskCreatePinnedToCore(void (*fn)(void*), const char*, unsigned, void*, int, TaskHandle_t* handle, int) {
    ++starts;
    if (!allowStart) return 0;
    workerTask = fn;
    *handle = reinterpret_cast<void*>(1);
    return pdPASS;
}
inline void xTaskNotifyGive(TaskHandle_t) { ++notifications; }
inline unsigned ulTaskNotifyTake(int clear, uint32_t) {
    if (!notifications) throw WorkerIdle{};
    const auto count = notifications;
    notifications = clear == pdTRUE ? 0 : count - 1;
    return count;
}
"""

TEST = r"""
#include "task_network_internal.h"
#include "device_pairing.h"
#include <cstdlib>
#include <iostream>

void (*workerTask)(void*) = nullptr;
unsigned notifications = 0, starts = 0, cloudCalls = 0, errors = 0;
bool enabled = false, allowStart = false;
bool pairingEnabled() { return enabled; }
void pairingCloudWork() { ++cloudCalls; }
void webLog(uint8_t, uint8_t, const char*) { ++errors; }

void require(bool ok, const char* message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

void runUntilIdle() {
    try { workerTask(nullptr); } catch (const WorkerIdle&) {}
}

int main() {
    startCloudWorker();
    requestCloudWork();
    require(starts == 0 && notifications == 0, "Unenrolled firmware must stay local");

    enabled = true;
    startCloudWorker();
    requestCloudWork();
    require(starts == 1 && errors == 1 && notifications == 0, "Failed task creation must leave local handling available");

    allowStart = true;
    startCloudWorker();
    startCloudWorker();
    require(starts == 2 && workerTask, "Enrolled firmware needs a single upload worker");

    requestCloudWork();
    requestCloudWork();
    requestCloudWork();
    require(cloudCalls == 0, "The network loop must only signal the upload worker");
    runUntilIdle();
    require(cloudCalls == 1, "Pending requests must coalesce into one paired transport call");

    requestCloudWork();
    runUntilIdle();
    require(cloudCalls == 2, "The paired transport must process later requests");
    std::cout << "Paired cloud worker scheduling and local fallback passed.\n";
}
"""


def main():
    compiler = shutil.which("g++")
    if not compiler:
        raise SystemExit("Install a host g++ compiler to run cloud worker checks.")
    root = Path(__file__).resolve().parent.parent
    core = root / "src/core"
    paired_source = (core / "device_pairing.cpp").read_text(encoding="utf-8")
    if '"/api/device-setup/"' not in paired_source or 'post(api("telemetry")' not in paired_source:
        raise SystemExit("Firmware is missing the paired API upload path.")
    for source in (root / "HyGrow_IoT.ino", *core.glob("*.cpp"), *core.glob("*.h")):
        if "firestore.googleapis.com" in source.read_text(encoding="utf-8"):
            raise SystemExit(f"Direct Firestore traffic still configured in {source.name}.")

    with tempfile.TemporaryDirectory(prefix="hygrow-cloud-") as folder:
        work = Path(folder)
        shutil.copyfile(core / "cloud_worker.cpp", work / "cloud_worker.cpp")
        (work / "Arduino.h").write_text(ARDUINO)
        (work / "task_network_internal.h").write_text(
            "#pragma once\n#include <Arduino.h>\nvoid startCloudWorker();\nvoid requestCloudWork();\n"
        )
        (work / "device_pairing.h").write_text(
            "#pragma once\nbool pairingEnabled();\nvoid pairingCloudWork();\n"
        )
        (work / "state.h").write_text(
            "#pragma once\n#include <Arduino.h>\nconstexpr int LOG_ERR = 2;\n"
            "void webLog(uint8_t, uint8_t, const char*);\n"
        )
        (work / "test.cpp").write_text(TEST)
        executable = work / "cloud-test.exe"
        subprocess.run(
            [compiler, "-std=c++17", "-Wall", "-Wextra", "-I", str(work),
             str(work / "cloud_worker.cpp"), str(work / "test.cpp"), "-o", str(executable)],
            check=True,
        )
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
