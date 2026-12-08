#pragma once
#include "decoders.h"
// All radio configs live here. Add new devices as new entries.
struct Profile {
  const char* name; float freq, br, dev, bw; uint8_t sync[4]; uint8_t synclen; uint8_t pre; uint8_t len;
  int (*decode)(const uint8_t*, int, char*, size_t);  // nullptr = raw logging only
};
static const Profile PROFILES[] = {
  // name        MHz      kbps   devkHz bwkHz  sync            slen pre len decoder
  {"wh65b",     868.345, 17.24, 30.0, 156.2, {0x2D,0xD4,0,0}, 2, 16, 17, decode_wh65b},
  {"wh65b_117", 868.345, 17.24, 30.0, 117.3, {0x2D,0xD4,0,0}, 2, 16, 17, decode_wh65b},
  {"wh65b_234", 868.345, 17.24, 30.0, 234.3, {0x2D,0xD4,0,0}, 2, 16, 17, decode_wh65b},
  {"any2dd4",   868.335, 17.24, 30.0, 234.3, {0x2D,0xD4,0,0}, 2, 16, 32, nullptr},  // diagnostics: raw only
  {"wh65b_f330",868.330, 17.24, 30.0, 156.2, {0x2D,0xD4,0,0}, 2, 16, 17, decode_wh65b},
  {"wh65b_f360",868.360, 17.24, 30.0, 156.2, {0x2D,0xD4,0,0}, 2, 16, 17, decode_wh65b},
};
static const int NPROF = sizeof(PROFILES) / sizeof(PROFILES[0]);
