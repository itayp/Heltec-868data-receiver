// Small settings web UI: status, settings form, radio profile, reboot, factory reset. Inline HTML, no filesystem.
// Auth: HTTP basic, user "admin", password = cfg.admin. With no admin password yet the page is served only to
// clients of the setup AP and the password must be set in the form.
#include <WebServer.h>
#include <WiFi.h>
#include "shared.h"
#include "state.h"
#include "profiles.h"
#include "settings.h"
#include "web.h"

extern volatile int cmdProfile, cmdTimeout; extern volatile bool cmdLabel, cmdSetup; extern char cmdLabelText[48];
static WebServer web(80);
static String scanOpts; static bool scanned = false;

static const char CSS[] = "<style>body{font:15px system-ui,sans-serif;max-width:34em;margin:1em auto;padding:0 12px;color:#222;background:#fafafa}"
  "h1{font-size:1.3em}h2{font-size:1.05em;margin:1.2em 0 .3em;border-bottom:1px solid #ccc}label{display:block;margin:.5em 0 .1em;font-size:.9em;color:#444}"
  "input,select{width:100%;box-sizing:border-box;padding:7px;font-size:15px}input[type=checkbox]{width:auto}button,.b{padding:9px 14px;font-size:15px;margin:.6em .4em .6em 0;"
  "background:#0a6;color:#fff;border:0;border-radius:4px;text-decoration:none;display:inline-block}.r{background:#b33}nav a{margin-right:1em}"
  "table{border-collapse:collapse}td{padding:2px 10px 2px 0}.m{color:#666;font-size:.85em}</style>";

static void esc(String& o, const char* s) {
  for (; *s; s++) { char c = *s; if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '"') o += "&quot;"; else o += c; }
}
static String head(const char* title) {
  String o; o.reserve(4096);
  o += "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>";
  esc(o, cfg.devname); o += "</title>"; o += CSS; o += "</head><body><h1>"; esc(o, cfg.devname); o += " &middot; "; o += title; o += "</h1>";
  o += "<nav><a href=/>Status</a><a href=/settings>Settings</a><a href=/status.json>JSON</a></nav>";
  return o;
}
static bool fromAp() { return apOn && web.client().localIP() == WiFi.softAPIP(); }
static bool authOk() {
  if (!cfg.admin[0]) {
    if (fromAp()) return true;
    web.send(403, "text/plain", "Admin password not set: connect to the setup AP to set it."); return false;
  }
  if (!web.authenticate("admin", cfg.admin)) { web.requestAuthentication(BASIC_AUTH, "SubGig (user: admin)"); return false; }
  return true;
}
static void redirectHome() { web.sendHeader("Location", "http://192.168.4.1/"); web.send(302, "text/plain", ""); }

static void statusJson(char* o, size_t n) {
  Snap s; portENTER_CRITICAL(&sMux); s = S; portEXIT_CRITICAL(&sMux);
  uint32_t now = millis(); bool sta = WiFi.status() == WL_CONNECTED;
  int k = snprintf(o, n,
    "{\"name\":\"%s\",\"fw\":\"%s\",\"chip\":\"%s\",\"uptime_s\":%lu,\"free_heap\":%lu,\"wifi\":\"%s\",\"wifi_rssi\":%d,\"ip\":\"%s\",\"mqtt\":%s,"
    "\"setup_ap\":%s,\"profile\":\"%s\",\"device\":\"%s\",\"label\":\"%s\",\"ok_total\":%lu,\"bad_total\":%lu,\"all_total\":%lu,"
    "\"last_rssi\":%.0f,\"noise_floor\":%.0f,\"last_valid_age_s\":%lu",
    cfg.devname, FW_VERSION, chipId, now / 1000, (unsigned long)ESP.getFreeHeap(), sta ? cfg.ssid : "", sta ? WiFi.RSSI() : 0,
    sta ? WiFi.localIP().toString().c_str() : "", mqttUp ? "true" : "false", apOn ? "true" : "false", s.profile, s.devName, s.label,
    (unsigned long)totOK, (unsigned long)totBad, (unsigned long)totAll, s.lastRssi, s.noise, s.lastValidMs ? (unsigned long)((now - s.lastValidMs) / 1000) : 0UL);
  if (s.haveWx) k += snprintf(o + k, n - k, ",\"temperature_C\":%.1f,\"humidity\":%u,\"wind_dir_deg\":%d,\"wind_avg_m_s\":%.1f,\"wind_max_m_s\":%.1f,\"rain_mm\":%.1f,\"uvi\":%d,\"light_lux\":%.0f,\"battery_ok\":%d",
    s.temp, s.hum, s.wdir, s.wavg, s.wgust, s.rain, s.uvi, s.lux, s.battOk);
  snprintf(o + k, n - k, "}");
}

static void hStatus() {
  if (!authOk()) return;
  Snap s; portENTER_CRITICAL(&sMux); s = S; portEXIT_CRITICAL(&sMux);
  uint32_t now = millis(), u = now / 1000; bool sta = WiFi.status() == WL_CONNECTED;
  String o = head("status"); o.replace("</head>", "</head>");
  o += "<meta http-equiv=refresh content=10><table>";
  char b[120];
  auto row = [&](const char* k, const char* v) { o += "<tr><td class=m>"; o += k; o += "</td><td>"; esc(o, v); o += "</td></tr>"; };
  row("Firmware", FW_VERSION); row("Chip id", chipId);
  snprintf(b, sizeof b, "%lud %02lu:%02lu:%02lu", u / 86400, u / 3600 % 24, u / 60 % 60, u % 60); row("Uptime", b);
  snprintf(b, sizeof b, "%s %s (%d dBm)", sta ? cfg.ssid : "not connected", sta ? WiFi.localIP().toString().c_str() : "", sta ? WiFi.RSSI() : 0); row("Wi-Fi", b);
  row("MQTT", mqttUp ? "connected" : "down"); row("Setup AP", apOn ? apName : "off");
  snprintf(b, sizeof b, "%s (device %s)", s.profile, s.devName); row("Radio profile", b);
  row("Label", s.label[0] ? s.label : "-");
  snprintf(b, sizeof b, "%lu ok / %lu bad / %lu all", (unsigned long)totOK, (unsigned long)totBad, (unsigned long)totAll); row("Packets", b);
  snprintf(b, sizeof b, "%.0f dBm, noise %.0f dBm", s.lastRssi, s.noise); row("Last RSSI", b);
  if (s.haveWx) {
    snprintf(b, sizeof b, "%.1f C, %u%% RH", s.temp, s.hum); row("Weather", b);
    snprintf(b, sizeof b, "%.1f (gust %.1f) m/s @ %d deg", s.wavg, s.wgust, s.wdir); row("Wind", b);
    snprintf(b, sizeof b, "%.1f mm, UVI %d, %.0f lx", s.rain, s.uvi, s.lux); row("Rain / light", b);
    snprintf(b, sizeof b, "%lu s ago", s.lastValidMs ? (unsigned long)((now - s.lastValidMs) / 1000) : 0UL); row("Last packet", b);
  }
  o += "</table><form method=post action=/reboot><button>Reboot</button> <a class='b r' href=/reset>Factory reset...</a></form></body></html>";
  web.send(200, "text/html", o);
}

static void hJson() {
  if (!authOk()) return;
  static char buf[900]; statusJson(buf, sizeof buf); web.send(200, "application/json", buf);
}

static void field(String& o, const char* id, const char* label, const char* val, const char* type = "text", const char* extra = "") {
  o += "<label for="; o += id; o += ">"; o += label; o += "</label><input id="; o += id; o += " name="; o += id; o += " type="; o += type;
  o += " "; o += extra; o += " value=\""; if (type[0] != 'p') esc(o, val); o += "\">";
}
static void hScan() {
  if (!authOk()) return;
  int n = WiFi.scanNetworks(); scanOpts = "";
  for (int i = 0; i < n && i < 20; i++) { scanOpts += "<option value=\""; esc(scanOpts, WiFi.SSID(i).c_str()); scanOpts += "\">"; }
  WiFi.scanDelete(); scanned = true;
  web.sendHeader("Location", "/settings"); web.send(302, "text/plain", "");
}
static void hSettings() {
  if (!authOk()) return;
  if (!scanned && apOn && WiFi.status() != WL_CONNECTED) { /* first visit in AP mode: list networks */ hScan(); return; }
  Snap s; portENTER_CRITICAL(&sMux); s = S; portEXIT_CRITICAL(&sMux);
  String o = head("settings");
  o += "<form method=post action=/save>";
  if (!cfg.admin[0]) o += "<p><b>First setup:</b> choose an admin password (min 6 characters). It protects this page and over-the-air updates.</p>";
  o += "<h2>Wi-Fi</h2>";
  field(o, "ssid", "Network name (SSID)", cfg.ssid, "text", "list=nets autocapitalize=off required");
  o += "<datalist id=nets>"; o += scanOpts; o += "</datalist> <a href=/scan class=m>rescan</a>";
  field(o, "wpass", cfg.ssid[0] ? "Wi-Fi password (blank = unchanged)" : "Wi-Fi password", "", "password");
  o += "<label><input type=checkbox name=openwifi> open network (no password)</label>";
  o += "<h2>MQTT</h2>";
  field(o, "mhost", "Broker host / IP", cfg.mhost);
  char pb[8]; snprintf(pb, sizeof pb, "%u", cfg.mport); field(o, "mport", "Port", pb, "number", "min=1 max=65535");
  field(o, "muser", "User (blank = anonymous)", cfg.muser); field(o, "mpass", "Password (blank = unchanged)", "", "password");
  o += "<label><input type=checkbox name=clearmq> clear MQTT password</label>";
  field(o, "prefix", "Base topic prefix", cfg.prefix); field(o, "haprefix", "Home Assistant discovery prefix", cfg.haprefix);
  o += "<h2>Device</h2>";
  field(o, "devname", "Device name (Home Assistant)", cfg.devname); field(o, "host", "Hostname (mDNS / OTA)", cfg.host);
  field(o, "admin", cfg.admin[0] ? "Admin password (blank = unchanged)" : "Admin password (required)", "", "password");
  snprintf(pb, sizeof pb, "%u", cfg.apDelay); field(o, "apdelay", "Open setup AP after N seconds without Wi-Fi", pb, "number", "min=30 max=3600");
  o += "<h2>Radio / display (applied immediately)</h2>";
  field(o, "label", "Label (site name for surveys)", s.label);
  o += "<label for=profile>Radio profile</label><select id=profile name=profile>";
  for (int i = 0; i < NPROF; i++) { o += "<option"; if (!strcmp(PROFILES[i].name, s.profile)) o += " selected"; o += ">"; o += PROFILES[i].name; o += "</option>"; }
  o += "</select>";
  snprintf(pb, sizeof pb, "%d", (int)uiTimeoutS); field(o, "timeout", "Screen timeout seconds (0 = always on)", pb, "number", "min=0 max=3600");
  o += "<button>Save</button></form></body></html>";
  web.send(200, "text/html", o);
}

static void doRestart(const char* msg) {
  String o = head("rebooting"); o += "<p>"; o += msg; o += "</p><p class=m>The device restarts in a few seconds. If the network changed, reconnect your phone to your normal Wi-Fi, "
    "then open <b>http://"; esc(o, cfg.host); o += ".local/</b> or look up its IP in your router.</p></body></html>";
  web.send(200, "text/html", o); web.client().flush(); delay(800); ESP.restart();
}
static bool setStr(char* dst, size_t n, const char* key, bool trim = true) {
  if (!web.hasArg(key)) return false;
  String v = web.arg(key); if (trim) v.trim();
  if (strcmp(dst, v.c_str()) == 0) return false;
  strlcpy(dst, v.c_str(), n); return true;
}
static void hSave() {
  if (!authOk()) return;
  bool freshAdmin = !cfg.admin[0], changed = false;
  String na = web.arg("admin");
  if (freshAdmin && na.length() < 6) { web.send(400, "text/plain", "Admin password required (min 6 characters). Go back."); return; }
  if (na.length() && na.length() < 6) { web.send(400, "text/plain", "Admin password too short (min 6). Go back."); return; }
  if (!web.arg("ssid").length()) { web.send(400, "text/plain", "SSID required. Go back."); return; }
  changed |= setStr(cfg.ssid, sizeof cfg.ssid, "ssid");
  if (web.hasArg("openwifi")) { if (cfg.wpass[0]) { cfg.wpass[0] = 0; changed = true; } }
  else if (web.arg("wpass").length()) { changed |= setStr(cfg.wpass, sizeof cfg.wpass, "wpass", false); }
  changed |= setStr(cfg.mhost, sizeof cfg.mhost, "mhost");
  if (web.hasArg("mport")) { int p = constrain(web.arg("mport").toInt(), 1, 65535); if (p != cfg.mport) { cfg.mport = p; changed = true; } }
  changed |= setStr(cfg.muser, sizeof cfg.muser, "muser");
  if (web.hasArg("clearmq")) { if (cfg.mpass[0]) { cfg.mpass[0] = 0; changed = true; } }
  else if (web.arg("mpass").length()) changed |= setStr(cfg.mpass, sizeof cfg.mpass, "mpass", false);
  char t[24]; strlcpy(t, web.arg("prefix").c_str(), sizeof t); cfgSanitizeTopic(t); if (t[0] && strcmp(t, cfg.prefix)) { strcpy(cfg.prefix, t); changed = true; }
  strlcpy(t, web.arg("haprefix").c_str(), sizeof t); cfgSanitizeTopic(t); if (t[0] && strcmp(t, cfg.haprefix)) { strcpy(cfg.haprefix, t); changed = true; }
  if (web.arg("devname").length()) changed |= setStr(cfg.devname, sizeof cfg.devname, "devname");
  if (web.arg("host").length()) {   // hostname: letters, digits, dash
    String h = web.arg("host"); h.trim(); String c; for (char ch : h) if (isalnum((unsigned char)ch) || ch == '-') c += ch;
    if (c.length() && c != cfg.host) { strlcpy(cfg.host, c.c_str(), sizeof cfg.host); changed = true; }
  }
  if (na.length()) { strlcpy(cfg.admin, na.c_str(), sizeof cfg.admin); changed = true; }
  if (web.hasArg("apdelay")) { int d = constrain(web.arg("apdelay").toInt(), 30, 3600); if (d != cfg.apDelay) { cfg.apDelay = d; changed = true; } }
  // live settings: applied by the radio / UI tasks, persisted there
  if (web.hasArg("label") && web.arg("label") != S.label) { strlcpy(cmdLabelText, web.arg("label").c_str(), sizeof cmdLabelText); cmdLabel = true; }
  if (web.hasArg("profile")) { for (int i = 0; i < NPROF; i++) if (web.arg("profile") == PROFILES[i].name && i != curProfile) cmdProfile = i; }
  if (web.hasArg("timeout") && web.arg("timeout").toInt() != uiTimeoutS) cmdTimeout = constrain(web.arg("timeout").toInt(), 0, 3600);
  if (changed) { cfgSave(); Serial.println("# settings saved via web, rebooting"); doRestart("Settings saved."); return; }
  web.sendHeader("Location", "/"); web.send(303, "text/plain", "");
}
static void hReboot() { if (!authOk()) return; doRestart("Rebooting."); }
static void hReset() {
  if (!authOk()) return;
  String o = head("factory reset");
  o += "<p>This erases <b>all</b> settings (Wi-Fi, MQTT, admin password, label, survey history). The device restarts in setup mode "
       "(access point <b>SubGig-Setup-xxxx</b>) and will not reconnect to your network until set up again.</p>"
       "<form method=post action=/factory><label><input type=checkbox name=yes value=1> Yes, erase everything</label><button class=r>Factory reset</button></form></body></html>";
  web.send(200, "text/html", o);
}
static void hFactory() {
  if (!authOk()) return;
  if (web.arg("yes") != "1") { web.send(400, "text/plain", "Tick the confirmation box. Go back."); return; }
  cfgFactoryReset(); Serial.println("# factory reset, rebooting");
  doRestart("All settings erased.");
}
static void hNotFound() {
  if (apOn && web.client().localIP() == WiFi.softAPIP()) { redirectHome(); return; }   // captive portal probes
  web.send(404, "text/plain", "not found");
}

void webBegin() {
  web.on("/", HTTP_GET, hStatus); web.on("/status.json", HTTP_GET, hJson); web.on("/settings", HTTP_GET, hSettings);
  web.on("/scan", HTTP_GET, hScan); web.on("/save", HTTP_POST, hSave); web.on("/reboot", HTTP_POST, hReboot);
  web.on("/reset", HTTP_GET, hReset); web.on("/factory", HTTP_POST, hFactory);
  web.onNotFound(hNotFound);
  web.begin();
}
void webLoop() { web.handleClient(); }
