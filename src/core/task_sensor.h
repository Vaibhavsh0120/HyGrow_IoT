#ifndef TASK_SENSOR_H
#define TASK_SENSOR_H

#include <Arduino.h>

// Compatibility helpers used by the main sketch task wrapper.
void initSensorTask();
void sensorTaskLoop();

struct WaterCalibrationResult
{
  uint32_t clientId;
  bool full;
  int millivolts;
  const char *error;
};
bool requestWaterCalibration(uint32_t clientId, bool full);
bool takeWaterCalibrationResult(WaterCalibrationResult &result);

#endif // TASK_SENSOR_H
