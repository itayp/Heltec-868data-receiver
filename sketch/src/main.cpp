// Heltec V4 FSK receiver (WH65B etc.). Radio loop runs on core 1 and never waits for the network.
#include <Arduino.h>
#include <RadioLib.h>
#include <SPI.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include "pins.h"
#include "profiles.h"
#include "shared.h"

char chipId[16], baseTopic[48], label[48] = "";
SPIClass spi(FSPI);
SX1262 radio = new Module(LORA_NSS, LORA_DIO1, LORA_RST, LORA_BUSY, spi);
Preferences prefs;
volatile bool rxFlag = false;
IRAM_ATTR void onRx() { rxFlag = true; }

int cur = 0;
uint32_t totOK = 0, totBad = 0, totAll = 0;
// window stats
uint32_t winOK = 0, winBad = 0, winAll = 0, winMaxGap = 0;
float winRssi[64]; int winRssiN = 0;
float winNoise[128]; int winNoiseN = 0;
uint32_t lastValidMs = 0, lastPktMs = 0;
uint8_t ring[10]; int ringN = 0, ringPos = 0;

bool applyProfile(int i) {
  const Profile& p = PROFILES[i];
  int s = radio.beginFSK(p.freq, p.br, p.dev, p.bw, 10, p.pre, TCXO_V, false);
  if (s == 0) s = radio.setSyncWord((uint8_t*)p.sync, p.synclen);
  if (s == 0) s = radio.setCRC(0);
  if (s == 0) s = radio.setDataShaping(RADIOLIB_SHAPING_NONE);
  if (s == 0) s = radio.setWhitening(false);
  if (s == 0) s = radio.fixedPacketLengthMode(p.len);
  if (s == 0) s = radio.setDio2AsRfSwitch(true);
  if (s == 0) s = radio.setRxBoostedGainMode(true);
  if (s == 0) { radio.setPacketReceivedAction(onRx); s = radio.startReceive(); }
  Serial.printf("# profile %d %s f=%.3f br=%.2f dev=%.1f bw=%.1f len=%d -> %d\n", i, p.name, p.freq, p.br, p.dev, p.bw, p.len, s);
  return s == 0;
}

float median(float* a, int n) { if (!n) return NAN; std::sort(a, a + n); return (n & 1) ? a[n / 2] : (a[n / 2 - 1] + a[n / 2]) / 2; }
static void jf(char* o, size_t n, const char* k, float v) { if (isnan(v)) snprintf(o + strlen(o), n - strlen(o), "\"%s\":null,", k); else snprintf(o + strlen(o), n - strlen(o), "\"%s\":%.1f,", k, v); }

void publishStats() {
  uint32_t now = millis();
  float rmed = median(winRssi, winRssiN);
  float rmin = winRssiN ? *std::min_element(winRssi, winRssi + winRssiN) : NAN;
  float rmax = winRssiN ? *std::max_element(winRssi, winRssi + winRssiN) : NAN;
  float nf = median(winNoise, winNoiseN);
  uint32_t openGap = lastValidMs ? now - lastValidMs : now;
  uint32_t longest = std::max(winMaxGap, openGap);
  ring[ringPos] = winOK; ringPos = (ringPos + 1) % 10; if (ringN < 10) ringN++;
  int sum = 0; for (int i = 0; i < ringN; i++) sum += ring[i];
  float succ10 = sum / (ringN * 60.0f / 16.0f) * 100.0f;
  float succW = winOK / (60.0f / 16.0f) * 100.0f;
  float succBoot = totOK / (now / 1000.0f / 16.0f) * 100.0f;
  char j[640] = "{";
  snprintf(j + 1, sizeof j - 1, "\"label\":\"%s\",\"profile\":\"%s\",\"fw\":\"%s\",\"uptime_s\":%lu,\"ok_total\":%lu,\"bad_total\":%lu,\"all_total\":%lu,"
    "\"ok_window\":%lu,\"bad_window\":%lu,\"all_window\":%lu,\"success_pct_window\":%.0f,\"success_pct_10m\":%.0f,\"success_pct_boot\":%.0f,",
    label, PROFILES[cur].name, FW_VERSION, now / 1000, totOK, totBad, totAll, winOK, winBad, winAll, succW, succ10, succBoot);
  jf(j, sizeof j, "rssi_median", rmed); jf(j, sizeof j, "rssi_min", rmin); jf(j, sizeof j, "rssi_max", rmax); jf(j, sizeof j, "noise_floor", nf);
  snprintf(j + strlen(j), sizeof j - strlen(j), "\"longest_gap_s\":%lu,\"last_valid_age_s\":%lu,\"wifi_rssi\":%d,\"free_heap\":%lu}",
    longest / 1000, lastValidMs ? (now - lastValidMs) / 1000 : 0, WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0, (unsigned long)ESP.getFreeHeap());
  Serial.printf("# stats %s\n", j);
  netPublish("stats", j);
  winOK = winBad = winAll = winMaxGap = 0; winRssiN = winNoiseN = 0;
}

void setup() {
  Serial.begin(115200);
  delay(2000);
  snprintf(chipId, sizeof chipId, "%012llx", ESP.getEfuseMac());
  snprintf(baseTopic, sizeof baseTopic, "heltec-wh65b/%s", chipId);
  prefs.begin("wh65b", false);
  prefs.getString("label", label, sizeof label);
  cur = prefs.getInt("profile", 0); if (cur < 0 || cur >= NPROF) cur = 0;
  Serial.printf("# heltec-wh65b fw %s chip %s label '%s'\n", FW_VERSION, chipId, label);
  pinMode(FEM_POWER, OUTPUT); digitalWrite(FEM_POWER, HIGH);
  pinMode(FEM_CSD, OUTPUT); digitalWrite(FEM_CSD, HIGH);
  pinMode(FEM_CTX, OUTPUT); digitalWrite(FEM_CTX, LOW);  // V4.3: RX LNA mode
  spi.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);
  applyProfile(cur);
  netStart();
}

void loop() {
  static uint32_t lastStat = 0, lastNoise = 0;
  uint32_t now = millis();
  if (cmdReboot) { delay(200); ESP.restart(); }
  if (cmdLabel) { cmdLabel = false; strlcpy(label, cmdLabelText, sizeof label); prefs.putString("label", label); Serial.printf("# label '%s'\n", label); }
  if (cmdProfile >= 0) { int p = cmdProfile; cmdProfile = -1; cur = p; prefs.putInt("profile", cur); applyProfile(cur); }

  if (rxFlag) {
    rxFlag = false;
    const Profile& p = PROFILES[cur];
    uint8_t buf[64]; int len = p.len;
    int s = radio.readData(buf, len);
    float rssi = radio.getRSSI();
    char hex[140]; for (int i = 0; i < len; i++) sprintf(hex + 2 * i, "%02x", buf[i]);
    char fields[420] = ""; int r = p.decode ? p.decode(buf, len, fields, sizeof fields) : DEC_RAW_ONLY;
    bool valid = r == DEC_OK;
    totAll++; winAll++;
    uint32_t sinceValid = lastValidMs ? now - lastValidMs : 0;
    if (valid) {
      totOK++; winOK++;
      if (lastValidMs) winMaxGap = std::max(winMaxGap, now - lastValidMs);
      lastValidMs = now;
      if (winRssiN < 64) winRssi[winRssiN++] = rssi;
    } else { totBad++; winBad++; }
    Serial.printf("RX %lu st=%d rssi=%.0f res=%d(%s) %s %s\n", now, s, rssi, r, FAIL_NAMES[r], hex, fields);
    char j[640];
    if (valid) {
      snprintf(j, sizeof j, "{%s,\"rssi\":%.0f,\"label\":\"%s\"}", fields, rssi, label);
      netPublish("wh65b", j);
    }
    snprintf(j, sizeof j, "{\"rssi\":%.0f,\"valid\":%s,\"fail\":\"%s\",\"hex\":\"%s\",\"profile\":\"%s\",\"since_valid_ms\":%lu,\"label\":\"%s\",\"uptime_s\":%lu}",
      rssi, valid ? "true" : "false", FAIL_NAMES[r], hex, p.name, sinceValid, label, now / 1000);
    netPublish("packet", j);
    lastPktMs = now;
    radio.startReceive();
  }
  // noise floor: instantaneous RSSI every 500 ms while idle (not right after a packet)
  if (now - lastNoise > 500 && now - lastPktMs > 100 && winNoiseN < 128) {
    lastNoise = now;
    winNoise[winNoiseN++] = radio.getRSSI(false);
  }
  if (now - lastStat >= 60000) { lastStat = now; publishStats(); }
}
