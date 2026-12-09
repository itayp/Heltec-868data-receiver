// Network task (core 0): Wi-Fi, setup AP + web UI, MQTT, Home Assistant discovery, ArduinoOTA. Never touches the radio.
#include <WiFi.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <PubSubClient.h>
#include <ArduinoOTA.h>
#include "shared.h"
#include "state.h"
#include "profiles.h"
#include "settings.h"
#include "web.h"
#include <strings.h>
static const char* const PAGE_NAMES[] = {"Weather", "Reception", "Channel", "Survey", "Packets", "System"};

QueueHandle_t netQueue;
volatile bool netUp = false, mqttUp = false, apOn = false;
volatile bool cmdReboot = false, cmdLabel = false, cmdSetup = false;
volatile int cmdProfile = -1;
char cmdLabelText[48], apName[24];
volatile int cmdLed = -1, cmdSurveyMin = 0, cmdDisplay = 0, cmdPage = -1, cmdContrast = -1, cmdTimeout = -1, cmdSvMin = 0;
volatile bool cmdSurveyFlag = false;
char cmdSurveyLabel[20];
static WiFiClient wc;
static PubSubClient mqtt(wc);
static DNSServer dns;

bool netPublish(const char* sub, const char* payload, bool retain) {
  Msg* m = (Msg*)malloc(sizeof(Msg));
  if (!m) return false;
  snprintf(m->topic, sizeof m->topic, "%s/%s", baseTopic, sub);
  strlcpy(m->payload, payload, sizeof m->payload);
  m->retain = retain;
  bool ok = xQueueSend(netQueue, &m, 0) == pdTRUE;
  if (!ok) free(m);
  return ok;
}

static void onMsg(char* topic, uint8_t* p, unsigned int n) {
  char v[48]; n = min(n, (unsigned)sizeof(v) - 1); memcpy(v, p, n); v[n] = 0;
  const char* t = topic + strlen(baseTopic) + 1;
  if (!strcmp(t, "set/label")) { strlcpy(cmdLabelText, v, sizeof cmdLabelText); cmdLabel = true; }
  else if (!strcmp(t, "set/profile")) {
    int idx = -1;
    if (v[0] >= '0' && v[0] <= '9') idx = atoi(v);
    else for (int i = 0; i < NPROF; i++) if (!strcmp(v, PROFILES[i].name)) idx = i;
    if (idx >= 0 && idx < NPROF) cmdProfile = idx;
  } else if (!strcmp(t, "set/reboot")) cmdReboot = true;
  else if (!strcmp(t, "set/setup")) { if (!strcmp(v, "portal")) cmdSetup = true; }
  else if (!strcmp(t, "set/screenshot")) cmdDisplay = 4;
  else if (!strcmp(t, "set/led")) cmdLed = (!strcasecmp(v, "on") || !strcmp(v, "1")) ? 1 : 0;
  else if (!strcmp(t, "set/screen")) cmdDisplay = !strcasecmp(v, "on") ? 1 : 2;
  else if (!strcmp(t, "set/timeout")) cmdTimeout = constrain(atoi(v), 0, 3600);
  else if (!strcmp(t, "set/contrast")) cmdContrast = constrain(atoi(v), 0, 255);
  else if (!strcmp(t, "set/page")) {
    int idx = -1;
    for (int i = 0; i < 6; i++) if (!strcasecmp(v, PAGE_NAMES[i])) idx = i;
    if (idx < 0 && v[0] >= '1' && v[0] <= '6') idx = atoi(v) - 1;
    if (idx >= 0) { cmdPage = idx; cmdDisplay = 1; }
  }
  else if (!strcmp(t, "set/survey_minutes")) cmdSvMin = constrain(atoi(v), 1, 60);
  else if (!strcmp(t, "set/display")) {
    if (!strcmp(v, "on")) cmdDisplay = 1;
    else if (!strcmp(v, "off")) cmdDisplay = 2;
    else if (!strcmp(v, "dump")) cmdDisplay = 3;
    else if (!strcmp(v, "screenshot")) cmdDisplay = 4;
    else if (!strncmp(v, "timeout ", 8)) cmdTimeout = constrain(atoi(v + 8), 0, 3600);  // "timeout 300", 0 = always on
    else if (v[0] == 'c') cmdContrast = constrain(atoi(v + 1), 0, 255);  // e.g. "c40"
    else if (v[0] >= '1' && v[0] <= '9') { cmdPage = atoi(v) - 1; cmdDisplay = 1; }  // pages 1..6
  } else if (!strcmp(t, "set/survey")) {  // payload: "start" (default minutes) | "<minutes> [label]" | "stop"
    cmdSurveyLabel[0] = 0;
    if (!strcmp(v, "stop")) cmdSurveyMin = -1;
    else if (!strcmp(v, "start")) cmdSurveyMin = 0;
    else { int m = atoi(v); if (m < 1 || m > 120) m = 10; cmdSurveyMin = m;
      const char* sp = strchr(v, ' '); if (!sp) sp = strchr(v, ','); if (sp) { while (*sp == ' ' || *sp == ',') sp++; strlcpy(cmdSurveyLabel, sp, sizeof cmdSurveyLabel); } }
    cmdSurveyFlag = true;
  }
}


// ---- Home Assistant discovery: common diagnostics + the entities of the selected device ----
struct Ent { const char* key; const char* name; const char* topic; const char* tpl; const char* unit; const char* dc; const char* sc; bool diag; };
static const Ent COMMON[] = {
  {"succ10", "Success % (10 min)", "stats", "success_pct_10m", "%", nullptr, "measurement", true},
  {"okw", "Valid packets (last min)", "stats", "ok_window", nullptr, nullptr, "measurement", true},
  {"badw", "Bad packets (last min)", "stats", "bad_window", nullptr, nullptr, "measurement", true},
  {"rssim", "Packet RSSI median", "stats", "rssi_median", "dBm", "signal_strength", "measurement", true},
  {"noise", "Noise floor", "stats", "noise_floor", "dBm", "signal_strength", "measurement", true},
  {"wifi", "Wi-Fi RSSI", "stats", "wifi_rssi", "dBm", "signal_strength", "measurement", true},
  {"uptime", "Uptime", "stats", "uptime_s", "s", "duration", nullptr, true},
  {"label", "Label", "stats", "label", nullptr, nullptr, nullptr, true},
  {"age", "Last valid packet age", "stats", "last_valid_age_s", "s", "duration", nullptr, true},
};

static void entPublish(const Ent& e) {
  char t[160], p[900];
  snprintf(t, sizeof t, "%s/sensor/subgig_%s/%s/config", cfg.haprefix, chipId, e.key);
  int n = snprintf(p, sizeof p,
    "{\"name\":\"%s\",\"uniq_id\":\"subgig_%s_%s\",\"stat_t\":\"%s/%s\",\"val_tpl\":\"{{ value_json.%s }}\","
    "\"avty_t\":\"%s/availability\"",
    e.name, chipId, e.key, baseTopic, e.topic, e.tpl, baseTopic);
  if (e.unit) n += snprintf(p + n, sizeof p - n, ",\"unit_of_meas\":\"%s\"", e.unit);
  if (e.dc) n += snprintf(p + n, sizeof p - n, ",\"dev_cla\":\"%s\"", e.dc);
  if (e.sc) n += snprintf(p + n, sizeof p - n, ",\"stat_cla\":\"%s\"", e.sc);
  if (e.diag) n += snprintf(p + n, sizeof p - n, ",\"ent_cat\":\"diagnostic\"");
  n += snprintf(p + n, sizeof p - n,
    ",\"dev\":{\"ids\":[\"subgig_%s\"],\"name\":\"%s\",\"mf\":\"Heltec\",\"mdl\":\"WiFi LoRa 32 V4 (SX1262)\",\"sw\":\"%s\"}}",
    chipId, cfg.devname, FW_VERSION);
  mqtt.publish(t, p, true);
  mqtt.loop();
}
static int discProfile = -1;
// Publishes entities of the current device and removes (empty retained config) those of other devices.
static void discoveryDevice() {
  int pi = curProfile; const Device* cur = PROFILES[pi].device;
  for (int d = 0; d < NDEVICES; d++) {
    if (DEVICES[d] == cur) continue;
    for (int i = 0; i < DEVICES[d]->nents; i++) {
      const HaEnt& h = DEVICES[d]->ents[i]; bool shared = false;
      for (int k = 0; k < cur->nents; k++) if (!strcmp(cur->ents[k].key, h.key)) shared = true;
      if (shared) continue;
      char t[160]; snprintf(t, sizeof t, "%s/sensor/subgig_%s/%s/config", cfg.haprefix, chipId, h.key);
      mqtt.publish(t, "", true); mqtt.loop();
    }
  }
  for (int i = 0; i < cur->nents; i++) {
    const HaEnt& h = cur->ents[i];
    Ent e = {h.key, h.name, cur->topic, h.tpl, h.unit, h.dc, h.sc, false};
    entPublish(e);
  }
  discProfile = pi;
  Serial.printf("# discovery for device %s (%d entities)\n", cur->id, cur->nents);
}
static void discovery() {
  for (const Ent& e : COMMON) entPublish(e);
  discoveryDevice();
}

static void ctl(const char* comp, const char* key, const char* name, const char* extra) {
  char t[160], p[1000];
  snprintf(t, sizeof t, "%s/%s/subgig_%s/%s/config", cfg.haprefix, comp, chipId, key);
  snprintf(p, sizeof p, "{\"name\":\"%s\",\"uniq_id\":\"subgig_%s_%s\",\"avty_t\":\"%s/availability\",%s,"
    "\"dev\":{\"ids\":[\"subgig_%s\"],\"name\":\"%s\",\"mf\":\"Heltec\",\"mdl\":\"WiFi LoRa 32 V4 (SX1262)\",\"sw\":\"%s\"}}",
    name, chipId, key, baseTopic, extra, chipId, cfg.devname, FW_VERSION);
  mqtt.publish(t, p, true); mqtt.loop();
}
static void discoveryControls() {
  char x[700]; const char* B = baseTopic;
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/screen\",\"stat_t\":\"%s/state/screen\",\"val_tpl\":\"{{ value_json.on }}\",\"pl_on\":\"on\",\"pl_off\":\"off\",\"stat_on\":\"on\",\"stat_off\":\"off\",\"icon\":\"mdi:monitor\"", B, B);
  ctl("switch", "screen", "Screen", x);
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/timeout\",\"stat_t\":\"%s/state/screen\",\"val_tpl\":\"{{ value_json.timeout }}\",\"min\":0,\"max\":3600,\"step\":10,\"mode\":\"box\",\"unit_of_meas\":\"s\",\"ent_cat\":\"config\",\"icon\":\"mdi:timer-outline\"", B, B);
  ctl("number", "screen_timeout", "Screen timeout", x);
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/page\",\"stat_t\":\"%s/state/screen\",\"val_tpl\":\"{{ value_json.page }}\",\"options\":[\"Weather\",\"Reception\",\"Channel\",\"Survey\",\"Packets\",\"System\"],\"icon\":\"mdi:book-open-page-variant\"", B, B);
  ctl("select", "screen_page", "Screen page", x);
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/contrast\",\"stat_t\":\"%s/state/screen\",\"val_tpl\":\"{{ value_json.contrast }}\",\"min\":0,\"max\":255,\"step\":1,\"mode\":\"box\",\"ent_cat\":\"config\",\"icon\":\"mdi:brightness-6\"", B, B);
  ctl("number", "contrast", "Contrast", x);
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/led\",\"stat_t\":\"%s/state/radio\",\"val_tpl\":\"{{ value_json.led }}\",\"pl_on\":\"on\",\"pl_off\":\"off\",\"stat_on\":\"on\",\"stat_off\":\"off\",\"icon\":\"mdi:led-on\"", B, B);
  ctl("switch", "led", "Packet LED", x);
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/survey\",\"pl_prs\":\"start\",\"icon\":\"mdi:play-circle-outline\"", B);
  ctl("button", "survey_start", "Start survey", x);
  snprintf(x, sizeof x, "\"cmd_t\":\"%s/set/survey_minutes\",\"stat_t\":\"%s/state/radio\",\"val_tpl\":\"{{ value_json.survey_minutes }}\",\"min\":1,\"max\":60,\"step\":1,\"mode\":\"box\",\"unit_of_meas\":\"min\",\"ent_cat\":\"config\",\"icon\":\"mdi:timer-cog-outline\"", B, B);
  ctl("number", "survey_minutes", "Survey minutes", x);
  snprintf(x, sizeof x, "\"stat_t\":\"%s/survey/last\",\"val_tpl\":\"{{ value_json.success_pct }}\",\"json_attr_t\":\"%s/survey/last\",\"unit_of_meas\":\"%%\",\"stat_cla\":\"measurement\",\"icon\":\"mdi:star-circle-outline\"", B, B);
  ctl("sensor", "survey_last", "Last survey success", x);
  snprintf(x, sizeof x, "\"stat_t\":\"%s/state/radio\",\"val_tpl\":\"{{ value_json.survey_state }}\",\"json_attr_t\":\"%s/state/radio\",\"json_attr_tpl\":\"{{ {'remaining_s': value_json.survey_remaining_s} | tojson }}\",\"icon\":\"mdi:radar\"", B, B);
  ctl("sensor", "survey_state", "Survey state", x);
}


static void wifiBegin() {
  WiFi.disconnect(); WiFi.begin(cfg.ssid, cfg.wpass);
}
static void apStart(bool forced, uint32_t now, bool& apForced, uint32_t& apSince) {
  WiFi.mode(cfg.ssid[0] ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(apName);
  delay(100);
  dns.setErrorReplyCode(DNSReplyCode::NoError); dns.start(53, "*", WiFi.softAPIP());
  apOn = true; apForced = forced; apSince = now; cmdDisplay = 1;
  Serial.printf("# setup AP '%s' at %s (%s)\n", apName, WiFi.softAPIP().toString().c_str(), forced ? "requested" : "wifi down");
  // AP+STA: the STA side keeps retrying the configured network (net task re-issues begin() every 20 s)
}
static void apStop() {
  dns.stop(); WiFi.softAPdisconnect(true); apOn = false;
  Serial.println("# setup AP closed");
}

static void netTask(void*) {
  uint32_t lastWifi = 0, lastMqtt = 0, downSince = millis(), apSince = 0; bool otaOn = false, wasUp = false, apForced = false;
  char avail[80]; snprintf(avail, sizeof avail, "%s/availability", baseTopic);
  snprintf(apName, sizeof apName, "SubGig-Setup-%s", chipId + strlen(chipId) - 4);
  WiFi.persistent(false); WiFi.setHostname(cfg.host);
  WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t info) {
    if (e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) Serial.printf("# wifi disconnected reason %d\n", info.wifi_sta_disconnected.reason);
    else if (e == ARDUINO_EVENT_WIFI_STA_GOT_IP) Serial.printf("# wifi connected ip %s rssi %d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  });
  bool conf = cfg.ssid[0] != 0;
  WiFi.mode(WIFI_STA);
  if (conf) {
    int n = WiFi.scanNetworks(); bool seen = false;
    for (int i = 0; i < n; i++) if (WiFi.SSID(i) == cfg.ssid) { seen = true; Serial.printf("# wifi scan: '%s' ch %d rssi %d auth %d\n", cfg.ssid, WiFi.channel(i), WiFi.RSSI(i), (int)WiFi.encryptionType(i)); }
    if (!seen) Serial.printf("# wifi scan: '%s' not visible (%d networks seen)\n", cfg.ssid, n);
    WiFi.scanDelete();
    WiFi.setAutoReconnect(true); wifiBegin(); lastWifi = millis();
  }
  webBegin();
  // not configured (or no admin password yet): the setup AP opens immediately and stays until settings are saved
  bool needSetup = !conf || !cfg.admin[0];
  if (needSetup) apStart(false, millis(), apForced, apSince);
  if (cfg.mhost[0]) mqtt.setServer(cfg.mhost, cfg.mport);
  mqtt.setBufferSize(1700); mqtt.setCallback(onMsg); mqtt.setSocketTimeout(4);
  for (;;) {
    uint32_t now = millis();
    bool up = conf && WiFi.status() == WL_CONNECTED;
    netUp = up;
    if (up && !wasUp) { wasUp = true; Serial.printf("# net up, free heap %lu\n", (unsigned long)ESP.getFreeHeap()); }
    if (!up && wasUp) { wasUp = false; downSince = now; mqttUp = false; }
    // ---- setup AP policy ----
    if (!apOn) {
      if (cmdSetup) { cmdSetup = false; apStart(true, now, apForced, apSince); }
      else if (conf && !up && now - downSince >= cfg.apDelay * 1000UL) apStart(false, now, apForced, apSince);
    } else {
      cmdSetup = false;
      if (!needSetup && conf && up && !apForced) apStop();                         // router came back: close the AP
      else if (!needSetup && apForced && now - apSince > 15 * 60000UL) apStop();   // requested portal times out
    }
    if (apOn) dns.processNextRequest();
    webLoop();
    if (!conf) { Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m); vTaskDelay(10); continue; }
    if (!up) {
      mqttUp = false;
      if (now - lastWifi > 20000) { lastWifi = now; wifiBegin(); }
      Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m);
      vTaskDelay(10); continue;
    }
    if (!otaOn) {
      if (cfg.admin[0]) { ArduinoOTA.setHostname(cfg.host); ArduinoOTA.setPassword(cfg.admin); ArduinoOTA.begin(); }
      else MDNS.begin(cfg.host);
      MDNS.addService("http", "tcp", 80);
      otaOn = true;
    }
    if (cfg.admin[0]) ArduinoOTA.handle();
    if (!cfg.mhost[0]) { Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m); vTaskDelay(20); continue; }
    if (!mqtt.connected()) {
      mqttUp = false;
      if (now - lastMqtt > 10000 || lastMqtt == 0) {
        lastMqtt = now;
        char cid[48]; snprintf(cid, sizeof cid, "subgig-sniffer-%s", chipId);
        bool ok = cfg.muser[0] ? mqtt.connect(cid, cfg.muser, cfg.mpass, avail, 1, true, "offline") : mqtt.connect(cid, nullptr, nullptr, avail, 1, true, "offline");
        if (ok) {
          mqtt.publish(avail, "online", true);
          char s[96]; snprintf(s, sizeof s, "%s/set/#", baseTopic); mqtt.subscribe(s);
          discovery(); discoveryControls(); mqttUp = true;
          Serial.println("# mqtt connected");
        } else Serial.printf("# mqtt connect failed state %d\n", mqtt.state());
      }
      Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m);
      vTaskDelay(20); continue;
    }
    mqtt.loop();
    if (curProfile != discProfile) discoveryDevice();   // profile (device) changed: follow it in HA
    Msg* m;
    if (xQueueReceive(netQueue, &m, 10 / portTICK_PERIOD_MS) == pdTRUE) { mqtt.publish(m->topic, m->payload, m->retain); free(m); }
  }
}

void netStart() {
  netQueue = xQueueCreate(16, sizeof(Msg*));
  xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, nullptr, 0);
}
