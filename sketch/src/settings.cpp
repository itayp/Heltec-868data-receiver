#include "settings.h"
#include <Preferences.h>
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#endif
Cfg cfg;

static const char* clean(const char* s) { return (s && strcmp(s, "CHANGE_ME")) ? s : ""; }

void cfgSanitizeTopic(char* s) {
  int n = 0;
  for (int i = 0; s[i]; i++) { char c = s[i]; if (isalnum((unsigned char)c) || c == '_' || c == '-' || c == '/') s[n++] = c; }
  s[n] = 0;
  while (n && s[n - 1] == '/') s[--n] = 0;
  char* p = s; while (*p == '/') p++; if (p != s) memmove(s, p, strlen(p) + 1);
}

void cfgLoad() {
  Preferences p; p.begin("cfg", false);
#ifdef HAVE_SECRETS
  // First boot after an update from a build with secrets.h: seed NVS once. ssid is written last, so an
  // interrupted seed is simply repeated. Never re-seeds after a factory reset ("noseed").
  if (!p.isKey("ssid") && !p.getBool("noseed", false)) {
    if (clean(WIFI_SSID)[0]) {
      p.putString("wpass", clean(WIFI_PASS)); p.putString("mhost", clean(MQTT_HOST)); p.putUShort("mport", MQTT_PORT);
      p.putString("muser", clean(MQTT_USER)); p.putString("mpass", clean(MQTT_PASS)); p.putString("admin", clean(OTA_PASS));
      p.putString("ssid", clean(WIFI_SSID));
      Serial.println("# settings seeded from build-time defaults");
    }
  }
#endif
  p.getString("ssid", cfg.ssid, sizeof cfg.ssid); p.getString("wpass", cfg.wpass, sizeof cfg.wpass);
  p.getString("mhost", cfg.mhost, sizeof cfg.mhost); cfg.mport = p.getUShort("mport", 1883);
  p.getString("muser", cfg.muser, sizeof cfg.muser); p.getString("mpass", cfg.mpass, sizeof cfg.mpass);
  strlcpy(cfg.prefix, p.getString("prefix", "subgig").c_str(), sizeof cfg.prefix);
  strlcpy(cfg.haprefix, p.getString("haprefix", "homeassistant").c_str(), sizeof cfg.haprefix);
  strlcpy(cfg.devname, p.getString("devname", "SubGig Sniffer").c_str(), sizeof cfg.devname);
  strlcpy(cfg.host, p.getString("host", "subgig-sniffer").c_str(), sizeof cfg.host);
  p.getString("admin", cfg.admin, sizeof cfg.admin);
  cfg.apDelay = p.getUShort("apdelay", 180);
  p.end();
  cfgSanitizeTopic(cfg.prefix); cfgSanitizeTopic(cfg.haprefix);
  if (!cfg.prefix[0]) strcpy(cfg.prefix, "subgig");
  if (!cfg.haprefix[0]) strcpy(cfg.haprefix, "homeassistant");
  if (!cfg.devname[0]) strcpy(cfg.devname, "SubGig Sniffer");
  if (!cfg.host[0]) strcpy(cfg.host, "subgig-sniffer");
  if (cfg.apDelay < 30) cfg.apDelay = 30;
}

bool cfgSave() {
  Preferences p; if (!p.begin("cfg", false)) return false;
  p.putString("wpass", cfg.wpass); p.putString("mhost", cfg.mhost); p.putUShort("mport", cfg.mport);
  p.putString("muser", cfg.muser); p.putString("mpass", cfg.mpass); p.putString("prefix", cfg.prefix);
  p.putString("haprefix", cfg.haprefix); p.putString("devname", cfg.devname); p.putString("host", cfg.host);
  p.putString("admin", cfg.admin); p.putUShort("apdelay", cfg.apDelay);
  p.putString("ssid", cfg.ssid);
  p.end(); return true;
}

void cfgFactoryReset() {
  const char* ns[] = {"cfg", "wh65b", "ui"};
  for (const char* n : ns) { Preferences p; p.begin(n, false); p.clear(); p.end(); }
  Preferences p; p.begin("cfg", false); p.putBool("noseed", true); p.end();
}
