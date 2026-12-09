#pragma once
#include "decoders.h"
// Device catalogue. One Device = decoder + Home Assistant entities + weather snapshot extractor.
// A radio profile (profiles.h) points at a Device. To add a device: see "Adding a device" in README.md.
struct HaEnt { const char* key; const char* name; const char* tpl; const char* unit; const char* dc; const char* sc; };
struct Wx { float temp; uint8_t hum; int wdir; float wavg, wgust, rain; int uvi; float lux; bool battOk; };
struct Device {
  const char* id;          // short name, shown on the OLED while waiting for a packet
  const char* topic;       // MQTT sub-topic (under <prefix>/<chip-id>/) for decoded JSON
  int (*decode)(const uint8_t*, int, char*, size_t);   // nullptr = raw logging only
  bool (*wx)(const uint8_t*, Wx&);                     // fills the OLED weather page; nullptr = no weather page
  const HaEnt* ents; int nents;                        // HA sensor entities, state from value_json.<tpl> on <topic>
};

static bool wh65b_wx(const uint8_t* b, Wx& w) {
  int traw = ((b[3] & 7) << 8) | b[4]; int wsr = b[6] | ((b[3] & 0x10) << 4); int uv = (b[10] << 8) | b[11];
  static const int up[] = {432, 851, 1210, 1570, 2017, 2450, 2761, 3100, 3512, 3918, 4277, 4650, 5029};
  int uvi = 0; while (uvi < 13 && up[uvi] < uv) uvi++;
  w.temp = (traw - 400) * 0.1f; w.hum = b[5]; w.wdir = b[2] | ((b[3] & 0x80) << 1);
  w.wavg = wsr * 0.125f * 0.51f; w.wgust = b[7] * 0.51f; w.rain = ((b[8] << 8) | b[9]) * 0.254f; w.uvi = uvi;
  w.lux = ((b[12] << 16) | (b[13] << 8) | b[14]) * 0.1f; w.battOk = !((b[3] >> 3) & 1);
  return true;
}
static const HaEnt WH65B_ENTS[] = {
  {"temp", "Temperature", "temperature_C", "°C", "temperature", "measurement"},
  {"hum", "Humidity", "humidity", "%", "humidity", "measurement"},
  {"wind", "Wind speed", "wind_avg_m_s", "m/s", "wind_speed", "measurement"},
  {"gust", "Wind gust", "wind_max_m_s", "m/s", "wind_speed", "measurement"},
  {"wdir", "Wind direction", "wind_dir_deg", "°", nullptr, "measurement"},
  {"rain", "Rain total", "rain_mm", "mm", "precipitation", "total_increasing"},
  {"uv", "UV index", "uvi", nullptr, nullptr, "measurement"},
  {"lux", "Illuminance", "light_lux", "lx", "illuminance", "measurement"},
  {"batt", "Battery OK (1=ok)", "battery_ok", nullptr, nullptr, nullptr},
};
static const Device DEV_WH65B = {"WH65B", "wh65b", decode_wh65b, wh65b_wx, WH65B_ENTS, sizeof(WH65B_ENTS) / sizeof(HaEnt)};
static const Device DEV_RAW = {"raw", "raw", nullptr, nullptr, nullptr, 0};
// Every device that has entities; used to remove stale HA entities when the profile changes.
static const Device* const DEVICES[] = {&DEV_WH65B, &DEV_RAW};
static const int NDEVICES = sizeof(DEVICES) / sizeof(DEVICES[0]);
