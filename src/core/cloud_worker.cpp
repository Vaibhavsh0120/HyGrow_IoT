#include "task_network_internal.h"
#include "device_pairing.h"
#include "state.h"

namespace {
TaskHandle_t s_worker = nullptr;

void cloudWorker(void *)
{
    for (;;)
    {
        // Collapse missed cadences into one attempt with the latest snapshot.
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        pairingCloudWork();
    }
}
}

void startCloudWorker()
{
    if (s_worker || !pairingEnabled()) return;
    if (xTaskCreatePinnedToCore(cloudWorker, "HyGrowCloud", 12288, nullptr, 1, &s_worker, 0) != pdPASS)
    {
        s_worker = nullptr;
        webLog(0, LOG_ERR, "HyGrow cloud worker could not start. Local telemetry remains available.");
    }
}

void requestCloudWork()
{
    if (s_worker) xTaskNotifyGive(s_worker);
}
