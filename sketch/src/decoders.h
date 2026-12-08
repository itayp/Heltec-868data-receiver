#pragma once
#include <Arduino.h>
// One decoder per device. Signature: returns 0 = valid, else a fail code (see FAIL_NAMES).
// On success writes JSON object *fields* (no braces) into json.
enum { DEC_OK = 0, DEC_BAD_FAMILY = 1, DEC_BAD_CRC = 2, DEC_SHORT = 3, DEC_RAW_ONLY = 4 };
static const char* FAIL_NAMES[] = {"ok", "bad_family", "bad_crc_or_sum", "short", "raw_only"};

static uint8_t crc8(const uint8_t* d, int n, uint8_t poly, uint8_t init) {
  uint8_t c = init;
  for (int i = 0; i < n; i++) { c ^= d[i]; for (int b = 0; b < 8; b++) c = (c & 0x80) ? (c << 1) ^ poly : c << 1; }
  return c;
}
// WH65B payload after sync 2D D4: FF II DD VT TT HH WW GG RR RR UU UU LL LL LL CC BB (port of rtl_433 fineoffset_WH24)
static int decode_wh65b(const uint8_t* b, int len, char* json, size_t n) {
  if (len < 17) return DEC_SHORT;
  if (b[0] != 0x24) return DEC_BAD_FAMILY;
  uint8_t crc = crc8(b, 16, 0x31, 0), sum = 0;
  for (int i = 0; i < 16; i++) sum += b[i];
  if (crc != 0 || sum != b[16]) return DEC_BAD_CRC;
  int wd = b[2] | ((b[3] & 0x80) << 1);
  int traw = ((b[3] & 7) << 8) | b[4];
  int wsr = b[6] | ((b[3] & 0x10) << 4);
  int uv = (b[10] << 8) | b[11];
  static const int up[] = {432, 851, 1210, 1570, 2017, 2450, 2761, 3100, 3512, 3918, 4277, 4650, 5029};
  int uvi = 0; while (uvi < 13 && up[uvi] < uv) uvi++;
  snprintf(json, n,
    "\"id\":%u,\"battery_ok\":%d,\"temperature_C\":%.1f,\"humidity\":%u,\"wind_dir_deg\":%d,"
    "\"wind_avg_m_s\":%.2f,\"wind_max_m_s\":%.2f,\"rain_mm\":%.1f,\"uv\":%d,\"uvi\":%d,\"light_lux\":%.1f",
    b[1], !((b[3] >> 3) & 1), (traw - 400) * 0.1f, b[5], wd, wsr * 0.125f * 0.51f, b[7] * 0.51f,
    ((b[8] << 8) | b[9]) * 0.254f, uv, uvi, ((b[12] << 16) | (b[13] << 8) | b[14]) * 0.1);
  return DEC_OK;
}
