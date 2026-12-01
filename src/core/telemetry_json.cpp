#include "telemetry.h"
#include <cmath>

uint8_t telemetrySensorStatus(const TelemetrySnapshot &s, SensorID id)
{
    if (!s.enabled[id]) return 0;
    if (!s.sampleSequence) return 3;
    if (s.sensors.last_err[id][0]) return 2;
    if (!s.sensors.last_ok_ms[id]) return 3;
    if (id == S_WL && !std::isfinite(s.sensors.wl_percent)) return 3;
    return 1;
}

static void reading(JsonObject out, const char *key, float value,
                    const TelemetrySnapshot &s, SensorID id)
{
    if (telemetrySensorStatus(s, id) == 1 && std::isfinite(value))
        out[key] = value;
    else
        out[key] = nullptr;
}

void writeTelemetryJson(JsonObject out, const TelemetrySnapshot &s, uint64_t nowMs)
{
    out["schemaVersion"] = HYGROW_SCHEMA_VERSION;
    out["deviceId"] = s.deviceId;
    out["hardwareId"] = s.hardwareId;
    out["bootId"] = s.bootId;
    out["firmwareVersion"] = HYGROW_FIRMWARE_VERSION;
    out["sampleSequence"] = s.sampleSequence;
    out["sampledUptimeMs"] = s.sampledUptimeMs;
    if (s.sampleSequence)
        out["sampleAgeMs"] = nowMs >= s.sampledUptimeMs ? nowMs - s.sampledUptimeMs : 0;
    else
        out["sampleAgeMs"] = nullptr;
    out["readIntervalMs"] = s.readIntervalMs;
    out["uptime_s"] = nowMs / 1000ULL;
    reading(out, "tds_ppm", s.sensors.tds_ppm, s, S_TDS);
    reading(out, "temp_c", s.sensors.temp_c, s, S_DHT);
    reading(out, "humidity", s.sensors.humidity, s, S_DHT);
    reading(out, "water_temp_c", s.sensors.water_temp_c, s, S_WTEMP);
    reading(out, "lux", s.sensors.lux, s, S_LIGHT);
    reading(out, "wl_percent", s.sensors.wl_percent, s, S_WL);
    reading(out, "ph_val", s.sensors.ph_val, s, S_PH);
    if (!s.simulated[S_PH]) reading(out, "ph_voltage_mv", s.sensors.ph_voltage_mv, s, S_PH);
    else out["ph_voltage_mv"] = nullptr;
    reading(out, "vpd_kpa", s.sensors.vpd_kpa, s, S_DHT);
    out["tds_comp_using_fake_water_temp"] = telemetrySensorStatus(s, S_TDS) == 1 &&
        !s.simulated[S_TDS] && s.sensors.tds_comp_using_fake_water_temp;

    static const char *names[S_COUNT] = {"water_level", "light", "tds", "dht", "ph", "water_temp"};
    static const char *states[] = {"disabled", "healthy", "failing", "waiting"};
    JsonObject health = out["sensorStatus"].to<JsonObject>();
    for (int i = 0; i < S_COUNT; ++i)
    {
        JsonObject sensor = health[names[i]].to<JsonObject>();
        sensor["enabled"] = s.enabled[i];
        sensor["simulated"] = s.simulated[i];
        sensor["state"] = states[telemetrySensorStatus(s, static_cast<SensorID>(i))];
    }
}

void writeDashboardTelemetry(JsonObject out, const TelemetrySnapshot &s, uint64_t nowMs)
{
    writeTelemetryJson(out, s, nowMs);
    out["type"] = "data";
    out["core_id_of_producer"] = 1;
    // Preserve the existing embedded dashboard without another sampling path.
    out["tds"] = out["tds_ppm"];
    out["temp"] = out["temp_c"];
    out["hum"] = out["humidity"];
    out["w_t"] = out["water_temp_c"];
    out["tds_fake_wt_comp"] = out["tds_comp_using_fake_water_temp"];
    if (s.enabled[S_WL] && !s.simulated[S_WL] && s.sampleSequence && s.sensors.last_ok_ms[S_WL] &&
        !s.sensors.last_err[S_WL][0] && s.sensors.wl_voltage_mv >= 0)
        out["wl_voltage_mv"] = s.sensors.wl_voltage_mv;
    else
        out["wl_voltage_mv"] = nullptr;
    JsonArray codes = out["s_ok"].to<JsonArray>();
    for (int i = 0; i < S_COUNT; ++i)
        codes.add(telemetrySensorStatus(s, static_cast<SensorID>(i)));
}

static JsonObject cloudSensor(JsonObject sensors, JsonObjectConst health,
                              const char *name, const char *localName)
{
    JsonObject sensor = sensors[name].to<JsonObject>();
    sensor["state"].set(health[localName]["state"]);
    sensor["simulated"].set(health[localName]["simulated"]);
    return sensor;
}

// Project the LAN snapshot into one group per physical sensor.
static void writeCompactTelemetry(JsonObject out, JsonObjectConst local)
{
    out["status"] = "Online";
    JsonObject device = out["device"].to<JsonObject>();
    device["hardwareId"].set(local["hardwareId"]);
    device["firmwareVersion"].set(local["firmwareVersion"]);

    JsonObject sample = out["sample"].to<JsonObject>();
    sample["bootId"].set(local["bootId"]);
    sample["sequence"].set(local["sampleSequence"]);
    sample["sampledUptimeMs"].set(local["sampledUptimeMs"]);
    sample["ageMs"].set(local["sampleAgeMs"]);
    sample["readIntervalMs"].set(local["readIntervalMs"]);

    const JsonObjectConst health = local["sensorStatus"].as<JsonObjectConst>();
    JsonObject sensors = out["sensors"].to<JsonObject>();
    JsonObject dht = cloudSensor(sensors, health, "dht", "dht");
    dht["temperatureC"].set(local["temp_c"]);
    dht["humidityPercent"].set(local["humidity"]);
    dht["vpdKpa"].set(local["vpd_kpa"]);
    JsonObject tds = cloudSensor(sensors, health, "tds", "tds");
    tds["ppm"].set(local["tds_ppm"]);
    tds["usesFallbackWaterTemperature"].set(local["tds_comp_using_fake_water_temp"]);
    JsonObject ph = cloudSensor(sensors, health, "ph", "ph");
    ph["value"].set(local["ph_val"]);
    ph["voltageMv"].set(local["ph_voltage_mv"]);
    cloudSensor(sensors, health, "waterTemperature", "water_temp")["temperatureC"].set(local["water_temp_c"]);
    cloudSensor(sensors, health, "waterLevel", "water_level")["percent"].set(local["wl_percent"]);
    cloudSensor(sensors, health, "light", "light")["lux"].set(local["lux"]);
}

bool writeStatusTelemetry(JsonObject out, const TelemetrySnapshot &s,
                          uint64_t nowMs)
{
    JsonDocument local;
    writeTelemetryJson(local.to<JsonObject>(), s, nowMs);
    if (local.overflowed()) return false;
    writeCompactTelemetry(out, local.as<JsonObjectConst>());
    out["name"] = s.deviceId;
    // Keep the public status shape for older LAN readers. Local-only boards
    // have no cloud receipt timestamp.
    out["lastUpdated"] = nullptr;
    return true;
}
