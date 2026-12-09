#pragma once
#include "devices.h"
// Radio profiles: frequency/modem settings + the Device that decodes them. Add new devices as new entries
// at the END of the list (the index is stored in NVS).
struct Profile {
  const char* name; float freq, br, dev, bw; uint8_t sync[4]; uint8_t synclen; uint8_t pre; uint8_t len;
  const Device* device;
};
static const Profile PROFILES[] = {
  // name        MHz      kbps   devkHz bwkHz  sync            slen pre len device
  {"wh65b",     868.345, 17.24, 30.0, 156.2, {0x2D,0xD4,0,0}, 2, 16, 17, &DEV_WH65B},
  {"wh65b_117", 868.345, 17.24, 30.0, 117.3, {0x2D,0xD4,0,0}, 2, 16, 17, &DEV_WH65B},
  {"wh65b_234", 868.345, 17.24, 30.0, 234.3, {0x2D,0xD4,0,0}, 2, 16, 17, &DEV_WH65B},
  {"any2dd4",   868.335, 17.24, 30.0, 234.3, {0x2D,0xD4,0,0}, 2, 16, 32, &DEV_RAW},  // diagnostics: raw only
  {"wh65b_f330",868.330, 17.24, 30.0, 156.2, {0x2D,0xD4,0,0}, 2, 16, 17, &DEV_WH65B},
  {"wh65b_f360",868.360, 17.24, 30.0, 156.2, {0x2D,0xD4,0,0}, 2, 16, 17, &DEV_WH65B},
  {"raw",       868.345, 17.24, 30.0, 234.3, {0x2D,0xD4,0,0}, 2, 16, 32, &DEV_RAW},  // generic sniffer: logs hex, no decode
};
static const int NPROF = sizeof(PROFILES) / sizeof(PROFILES[0]);
