// Network task (core 0): Wi-Fi, MQTT, Home Assistant discovery, ArduinoOTA. Never touches the radio.
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoOTA.h>
#include "shared.h"
#include "profiles.h"
#include "secrets.h"
#include <strings.h>
static const char* const PAGE_NAMES[] = {"Weather", "Reception", "Channel", "Survey", "Packets", "System"};

QueueHandle_t netQueue;
volatile bool netUp = false, mqttUp = false;
volatile bool cmdReboot = false, cmdLabel = false;
volatile int cmdProfile = -1;
char cmdLabelText[48];
volatile int cmdLed = -1, cmdSurveyMin = 0, cmdDisplay = 0, cmdPage = -1, cmdContrast = -1, cmdTimeout = -1, cmdSvMin = 0;
volatile bool cmdSurveyFlag = false;
char cmdSurveyLabel[20];
static WiFiClient wc;
static PubSubClient mqtt(wc);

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

struct Ent { const char* key; const char* name; const char* topic; const char* tpl; const char* unit; const char* dc; const char* sc; bool diag; };
static const Ent ENTS[] = {
  {"temp", "Temperature", "wh65b", "temperature_C", "°C", "temperature", "measurement", false},
  {"hum", "Humidity", "wh65b", "humidity", "%", "humidity", "measurement", false},
  {"wind", "Wind speed", "wh65b", "wind_avg_m_s", "m/s", "wind_speed", "measurement", false},
  {"gust", "Wind gust", "wh65b", "wind_max_m_s", "m/s", "wind_speed", "measurement", false},
  {"wdir", "Wind direction", "wh65b", "wind_dir_deg", "°", nullptr, "measurement", false},
  {"rain", "Rain total", "wh65b", "rain_mm", "mm", "precipitation", "total_increasing", false},
  {"uv", "UV index", "wh65b", "uvi", nullptr, nullptr, "measurement", false},
  {"lux", "Illuminance", "wh65b", "light_lux", "lx", "illuminance", "measurement", false},
  {"batt", "Battery OK (1=ok)", "wh65b", "battery_ok", nullptr, nullptr, nullptr, false},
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

static void discovery() {
  char t[160], p[900];
  for (const Ent& e : ENTS) {
    snprintf(t, sizeof t, "homeassistant/sensor/subgig_%s/%s/config", chipId, e.key);
    int n = snprintf(p, sizeof p,
      "{\"name\":\"%s\",\"uniq_id\":\"subgig_%s_%s\",\"stat_t\":\"%s/%s\",\"val_tpl\":\"{{ value_json.%s }}\","
      "\"avty_t\":\"%s/availability\"",
      e.name, chipId, e.key, baseTopic, e.topic, e.tpl, baseTopic);
    if (e.unit) n += snprintf(p + n, sizeof p - n, ",\"unit_of_meas\":\"%s\"", e.unit);
    if (e.dc) n += snprintf(p + n, sizeof p - n, ",\"dev_cla\":\"%s\"", e.dc);
    if (e.sc) n += snprintf(p + n, sizeof p - n, ",\"stat_cla\":\"%s\"", e.sc);
    if (e.diag) n += snprintf(p + n, sizeof p - n, ",\"ent_cat\":\"diagnostic\"");
    n += snprintf(p + n, sizeof p - n,
      ",\"dev\":{\"ids\":[\"subgig_%s\"],\"name\":\"SubGig Sniffer\",\"mf\":\"Heltec\",\"mdl\":\"WiFi LoRa 32 V4 (SX1262)\",\"sw\":\"%s\"}}",
      chipId, FW_VERSION);
    mqtt.publish(t, p, true);
    mqtt.loop();
  }
}

static void ctl(const char* comp, const char* key, const char* name, const char* extra) {
  char t[160], p[1000];
  snprintf(t, sizeof t, "homeassistant/%s/subgig_%s/%s/config", comp, chipId, key);
  snprintf(p, sizeof p, "{\"name\":\"%s\",\"uniq_id\":\"subgig_%s_%s\",\"avty_t\":\"%s/availability\",%s,"
    "\"dev\":{\"ids\":[\"subgig_%s\"],\"name\":\"SubGig Sniffer\",\"mf\":\"Heltec\",\"mdl\":\"WiFi LoRa 32 V4 (SX1262)\",\"sw\":\"%s\"}}",
    name, chipId, key, baseTopic, extra, chipId, FW_VERSION);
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

static bool wifiConfigured() { return strcmp(WIFI_SSID, "CHANGE_ME") != 0; }

static void netTask(void*) {
  uint32_t lastWifi = 0, lastMqtt = 0; bool otaOn = false;
  char avail[80]; snprintf(avail, sizeof avail, "%s/availability", baseTopic);
  if (wifiConfigured()) {
    WiFi.mode(WIFI_STA); WiFi.setHostname("subgig-sniffer");
    WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t info) {
      if (e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) Serial.printf("# wifi disconnected reason %d\n", info.wifi_sta_disconnected.reason);
      else if (e == ARDUINO_EVENT_WIFI_STA_GOT_IP) Serial.printf("# wifi connected ip %s rssi %d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
    });
    int n = WiFi.scanNetworks(); bool seen = false;
    for (int i = 0; i < n; i++) if (WiFi.SSID(i) == WIFI_SSID) { seen = true; Serial.printf("# wifi scan: '%s' ch %d rssi %d auth %d\n", WIFI_SSID, WiFi.channel(i), WiFi.RSSI(i), (int)WiFi.encryptionType(i)); }
    if (!seen) Serial.printf("# wifi scan: '%s' not visible (%d networks seen)\n", WIFI_SSID, n);
    WiFi.scanDelete();
    WiFi.setAutoReconnect(true); WiFi.begin(WIFI_SSID, WIFI_PASS); lastWifi = millis();
  }
  mqtt.setServer(MQTT_HOST, MQTT_PORT); mqtt.setBufferSize(1700); mqtt.setCallback(onMsg); mqtt.setSocketTimeout(4);
  for (;;) {
    if (!wifiConfigured()) { Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m); vTaskDelay(500); continue; }
    netUp = WiFi.status() == WL_CONNECTED;
    if (!netUp) {
      mqttUp = false;
      if (millis() - lastWifi > 20000) { lastWifi = millis(); WiFi.disconnect(); WiFi.begin(WIFI_SSID, WIFI_PASS); }
      Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m);
      vTaskDelay(500); continue;
    }
    if (!otaOn) { ArduinoOTA.setHostname("subgig-sniffer"); ArduinoOTA.setPassword(OTA_PASS); ArduinoOTA.begin(); otaOn = true; }
    ArduinoOTA.handle();
    if (!mqtt.connected()) {
      mqttUp = false;
      if (millis() - lastMqtt > 10000 || lastMqtt == 0) {
        lastMqtt = millis();
        char cid[40]; snprintf(cid, sizeof cid, "subgig-sniffer-%s", chipId);
        if (mqtt.connect(cid, MQTT_USER, MQTT_PASS, avail, 1, true, "offline")) {
          mqtt.publish(avail, "online", true);
          char s[96]; snprintf(s, sizeof s, "%s/set/#", baseTopic); mqtt.subscribe(s);
          discovery(); discoveryControls(); mqttUp = true;
          Serial.println("# mqtt connected");
        } else Serial.printf("# mqtt connect failed state %d\n", mqtt.state());
      }
      Msg* m; while (xQueueReceive(netQueue, &m, 0) == pdTRUE) free(m);
      vTaskDelay(100); continue;
    }
    mqtt.loop();
    Msg* m;
    if (xQueueReceive(netQueue, &m, 50 / portTICK_PERIOD_MS) == pdTRUE) { mqtt.publish(m->topic, m->payload, m->retain); free(m); }
  }
}

void netStart() {
  netQueue = xQueueCreate(16, sizeof(Msg*));
  xTaskCreatePinnedToCore(netTask, "net", 10240, nullptr, 1, nullptr, 0);
}
