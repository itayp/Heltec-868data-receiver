// Network task (core 0): Wi-Fi, MQTT, Home Assistant discovery, ArduinoOTA. Never touches the radio.
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoOTA.h>
#include "shared.h"
#include "profiles.h"
#include "secrets.h"

QueueHandle_t netQueue;
volatile bool netUp = false, mqttUp = false;
volatile bool cmdReboot = false, cmdLabel = false;
volatile int cmdProfile = -1;
char cmdLabelText[48];
volatile int cmdLed = -1, cmdSurveyMin = 0, cmdDisplay = 0, cmdPage = -1, cmdContrast = -1;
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
  else if (!strcmp(t, "set/led")) cmdLed = (!strcmp(v, "on") || !strcmp(v, "1")) ? 1 : 0;
  else if (!strcmp(t, "set/display")) {
    if (!strcmp(v, "on")) cmdDisplay = 1;
    else if (!strcmp(v, "off")) cmdDisplay = 2;
    else if (!strcmp(v, "dump")) cmdDisplay = 3;
    else if (!strcmp(v, "screenshot")) cmdDisplay = 4;
    else if (v[0] == 'c') cmdContrast = constrain(atoi(v + 1), 0, 255);  // e.g. "c40"
    else if (v[0] >= '1' && v[0] <= '9') { cmdPage = atoi(v) - 1; cmdDisplay = 1; }  // pages 1..6
  } else if (!strcmp(t, "set/survey")) {  // payload: "<minutes> [label]" | "stop"
    cmdSurveyLabel[0] = 0;
    if (!strcmp(v, "stop")) cmdSurveyMin = -1;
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
    snprintf(t, sizeof t, "homeassistant/sensor/heltec_wh65b_%s/%s/config", chipId, e.key);
    int n = snprintf(p, sizeof p,
      "{\"name\":\"%s\",\"uniq_id\":\"heltec_wh65b_%s_%s\",\"stat_t\":\"%s/%s\",\"val_tpl\":\"{{ value_json.%s }}\","
      "\"avty_t\":\"%s/availability\"",
      e.name, chipId, e.key, baseTopic, e.topic, e.tpl, baseTopic);
    if (e.unit) n += snprintf(p + n, sizeof p - n, ",\"unit_of_meas\":\"%s\"", e.unit);
    if (e.dc) n += snprintf(p + n, sizeof p - n, ",\"dev_cla\":\"%s\"", e.dc);
    if (e.sc) n += snprintf(p + n, sizeof p - n, ",\"stat_cla\":\"%s\"", e.sc);
    if (e.diag) n += snprintf(p + n, sizeof p - n, ",\"ent_cat\":\"diagnostic\"");
    n += snprintf(p + n, sizeof p - n,
      ",\"dev\":{\"ids\":[\"heltec_wh65b_%s\"],\"name\":\"Heltec WH65B receiver\",\"mf\":\"Heltec\",\"mdl\":\"WiFi LoRa 32 V4 (SX1262)\",\"sw\":\"%s\"}}",
      chipId, FW_VERSION);
    mqtt.publish(t, p, true);
    mqtt.loop();
  }
}

static bool wifiConfigured() { return strcmp(WIFI_SSID, "CHANGE_ME") != 0; }

static void netTask(void*) {
  uint32_t lastWifi = 0, lastMqtt = 0; bool otaOn = false;
  char avail[80]; snprintf(avail, sizeof avail, "%s/availability", baseTopic);
  if (wifiConfigured()) {
    WiFi.mode(WIFI_STA); WiFi.setHostname("heltec-wh65b");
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
    if (!otaOn) { ArduinoOTA.setHostname("heltec-wh65b"); ArduinoOTA.setPassword(OTA_PASS); ArduinoOTA.begin(); otaOn = true; }
    ArduinoOTA.handle();
    if (!mqtt.connected()) {
      mqttUp = false;
      if (millis() - lastMqtt > 10000 || lastMqtt == 0) {
        lastMqtt = millis();
        char cid[40]; snprintf(cid, sizeof cid, "heltec-wh65b-%s", chipId);
        if (mqtt.connect(cid, MQTT_USER, MQTT_PASS, avail, 1, true, "offline")) {
          mqtt.publish(avail, "online", true);
          char s[96]; snprintf(s, sizeof s, "%s/set/#", baseTopic); mqtt.subscribe(s);
          discovery(); mqttUp = true;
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
