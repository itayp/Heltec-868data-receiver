#pragma once
// Persistent settings in NVS namespace "cfg". secrets.h (optional) only provides first-boot defaults.
#include <Arduino.h>
struct Cfg {
  char ssid[33], wpass[65];
  char mhost[64], muser[32], mpass[64]; uint16_t mport;
  char prefix[24], haprefix[24], devname[32], host[32];
  char admin[64];          // admin password: web UI (user "admin") and ArduinoOTA
  uint16_t apDelay;        // seconds without Wi-Fi before the setup AP opens
};
extern Cfg cfg;
void cfgLoad();                         // load (and seed from secrets.h if NVS is empty)
bool cfgSave();                         // write cfg to NVS
void cfgFactoryReset();                 // wipe all namespaces; secrets.h is NOT re-seeded afterwards
void cfgSanitizeTopic(char* s);         // keep [A-Za-z0-9_-/], trim slashes
