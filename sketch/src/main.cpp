// Heltec V4 FSK receiver (WH65B etc.). Radio loop runs on core 1 and never waits for the network or the display.
#include <Arduino.h>
#include <RadioLib.h>
#include <SPI.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include "pins.h"
#include "profiles.h"
#include "shared.h"
#include "state.h"

char chipId[16], baseTopic[48], label[48] = "";
Snap S;
portMUX_TYPE sMux = portMUX_INITIALIZER_UNLOCKED;
void uiStart();
SPIClass spi(FSPI);
SX1262 radio = new Module(LORA_NSS, LORA_DIO1, LORA_RST, LORA_BUSY, spi);
Preferences prefs;
volatile bool rxFlag = false;
IRAM_ATTR void onRx() { rxFlag = true; }

int cur = 0;
uint32_t totOK = 0, totBad = 0, totAll = 0;
uint32_t winOK = 0, winBad = 0, winAll = 0, winMaxGap = 0;
float winRssi[64]; int winRssiN = 0;
float winNoise[128]; int winNoiseN = 0;
uint32_t lastValidMs = 0, lastPktMs = 0;
uint8_t ring[10]; int ringN = 0, ringPos = 0;
bool ledEnabled = true; uint32_t ledOffAt = 0, lastRadioState = 0;
float noiseRing[40]; int noiseRingN = 0, noiseRingPos = 0;
float prevRain = -1;
int svDefaultMin = 10;

// ---- site survey (radio task only) ----
struct Survey { bool active = false; uint32_t start = 0, dur = 0, lastValid = 0, maxGap = 0; uint16_t ok = 0; uint16_t hr[121], hn[121]; uint32_t nn = 0; char lbl[20]; uint8_t mins = 10; } sv;
static int histMedian(const uint16_t* h, uint32_t total) {
  if (!total) return -120;
  uint32_t acc = 0;
  for (int i = 120; i >= 0; i--) { acc += h[i]; if (acc * 2 >= total) return -i; }  // bins index = -dBm
  return -120;
}
static uint8_t starsFor(int pct) { return pct >= 90 ? 5 : pct >= 75 ? 4 : pct >= 55 ? 3 : pct >= 30 ? 2 : 1; }

void updateSurveyLive(uint32_t now) {
  uint32_t el = now - sv.start;
  uint16_t exp = max<uint32_t>(1, el / 16000);
  portENTER_CRITICAL(&sMux);
  S.svState = 1; S.svStart = sv.start; S.svDur = sv.dur; S.svOk = sv.ok; S.svExpected = exp;
  S.svMedRssi = histMedian(sv.hr, sv.ok); S.svMedNoise = histMedian(sv.hn, sv.nn);
  S.svGapMs = std::max(sv.maxGap, now - sv.lastValid);
  portEXIT_CRITICAL(&sMux);
}

void finishSurvey(uint32_t now, bool completed) {
  sv.active = false;
  portENTER_CRITICAL(&sMux); S.svState = 0; portEXIT_CRITICAL(&sMux);
  if (!completed) { Serial.println("# survey cancelled"); return; }
  uint32_t expected = max<uint32_t>(1, sv.dur / 16000);
  int pct = std::min<uint32_t>(100, sv.ok * 100UL / expected);
  int rm = histMedian(sv.hr, sv.ok), nm = histMedian(sv.hn, sv.nn);
  uint32_t gap = std::max(sv.maxGap, now - sv.lastValid);
  SurveyResult r; memset(&r, 0, sizeof r);
  strlcpy(r.label, sv.lbl, sizeof r.label); r.pct = pct; r.rssi = rm; r.margin = sv.ok ? rm - nm : 0;
  r.stars = starsFor(pct); r.mins = sv.mins; r.gapS = min<uint32_t>(65535, gap / 1000);
  portENTER_CRITICAL(&sMux);
  int n = min<int>(S.nres, 4); memmove(&S.res[1], &S.res[0], n * sizeof(SurveyResult)); S.res[0] = r; S.nres = n + 1;
  S.svState = 2; S.svDone++;
  uint8_t blob[1 + 5 * sizeof(SurveyResult)]; blob[0] = S.nres; memcpy(blob + 1, S.res, 5 * sizeof(SurveyResult));
  portEXIT_CRITICAL(&sMux);
  prefs.putBytes("surv", blob, sizeof blob);
  char j[420];
  snprintf(j, sizeof j, "{\"label\":\"%s\",\"minutes\":%u,\"success_pct\":%d,\"ok\":%u,\"expected\":%lu,\"rssi_median\":%d,\"noise_floor\":%d,\"margin_db\":%d,"
    "\"longest_gap_s\":%u,\"stars\":%u,\"profile\":\"%s\",\"fw\":\"%s\",\"finished_uptime_s\":%lu}", r.label, r.mins, pct, sv.ok, (unsigned long)expected, rm, nm, r.margin, r.gapS, r.stars, PROFILES[cur].name, FW_VERSION, (unsigned long)(now / 1000));
  Serial.printf("# survey done %s\n", j);
  netPublish("survey", j, false);
  netPublish("survey/last", j, true);
}

void startSurvey(int minutes, const char* lbl) {
  memset(&sv, 0, sizeof sv);
  sv.active = true; sv.start = sv.lastValid = millis(); sv.mins = minutes; sv.dur = minutes * 60000UL;
  strlcpy(sv.lbl, (lbl && lbl[0]) ? lbl : label, sizeof sv.lbl);
  Serial.printf("# survey start %d min label '%s'\n", minutes, sv.lbl);
  updateSurveyLive(sv.start);
}

// ---- 16 s slot timeline ----
static void pushSlot(uint8_t hit) {  // call with lock held
  if (S.nslots == NSLOT) { memmove(S.slots, S.slots + 1, NSLOT - 1); S.nslots--; }
  S.slots[S.nslots++] = hit;
}
void tickSlots(uint32_t now) {
  if (!S.anchorMs) return;
  while (now > S.anchorMs + (S.missedSince + 1) * 16000UL + 3000) {
    portENTER_CRITICAL(&sMux); pushSlot(0); S.missedSince++; portEXIT_CRITICAL(&sMux);
    if (S.missedSince > 250) break;
  }
}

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
  portENTER_CRITICAL(&sMux); strlcpy(S.profile, p.name, sizeof S.profile); portEXIT_CRITICAL(&sMux);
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
  // a 60 s window can hold 4 packets of a 16 s cadence (expected 3.75): cap at 100
  succ10 = fminf(succ10, 100.0f); succW = fminf(succW, 100.0f); succBoot = fminf(succBoot, 100.0f);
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
  snprintf(baseTopic, sizeof baseTopic, "subgig/%s", chipId);
  prefs.begin("wh65b", false);
  prefs.getString("label", label, sizeof label);
  cur = prefs.getInt("profile", 0); if (cur < 0 || cur >= NPROF) cur = 0;
  ledEnabled = prefs.getBool("led", true); svDefaultMin = constrain(prefs.getInt("svmin", 10), 1, 60); S.svMinDefault = svDefaultMin;
  uint8_t blob[1 + 5 * sizeof(SurveyResult)];
  if (prefs.getBytes("surv", blob, sizeof blob) == sizeof blob && blob[0] <= 5) { S.nres = blob[0]; memcpy(S.res, blob + 1, 5 * sizeof(SurveyResult)); }
  strlcpy(S.label, label, sizeof S.label); S.ledOn = ledEnabled;
  Serial.printf("# subgig-sniffer fw %s chip %s label '%s' led %d surveys %u\n", FW_VERSION, chipId, label, ledEnabled, S.nres);
  pinMode(FEM_POWER, OUTPUT); digitalWrite(FEM_POWER, HIGH);
  pinMode(FEM_CSD, OUTPUT); digitalWrite(FEM_CSD, HIGH);
  pinMode(FEM_CTX, OUTPUT); digitalWrite(FEM_CTX, LOW);  // V4.3: RX LNA mode
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, LOW);
  spi.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_NSS);
  applyProfile(cur);
  netStart();
  uiStart();
}

void loop() {
  static uint32_t lastStat = 0, lastNoise = 0, lastSample = 0, lastBin = 0, lastSv = 0, lastNoiseCalc = 0;
  static int8_t binMax = -127; static bool markPending = false;
  uint32_t now = millis();
  if (cmdReboot) { delay(200); ESP.restart(); }
  if (cmdLabel) { cmdLabel = false; strlcpy(label, cmdLabelText, sizeof label); prefs.putString("label", label); Serial.printf("# label '%s'\n", label);
    portENTER_CRITICAL(&sMux); strlcpy(S.label, label, sizeof S.label); portEXIT_CRITICAL(&sMux); }
  if (cmdProfile >= 0) { int p = cmdProfile; cmdProfile = -1; cur = p; prefs.putInt("profile", cur); applyProfile(cur); }
  if (cmdLed >= 0) { ledEnabled = cmdLed; cmdLed = -1; prefs.putBool("led", ledEnabled); portENTER_CRITICAL(&sMux); S.ledOn = ledEnabled; portEXIT_CRITICAL(&sMux); Serial.printf("# led %d\n", ledEnabled); }
  if (cmdSurveyFlag) {
    cmdSurveyFlag = false; int m = cmdSurveyMin;
    if (m < 0) { if (sv.active) finishSurvey(now, false); }
    else if (sv.active) finishSurvey(now, false);   // a second start request cancels the running one
    else if (m > 0) startSurvey(m, cmdSurveyLabel);
    else startSurvey(svDefaultMin, "");
  }
  if (cmdSvMin > 0) { svDefaultMin = cmdSvMin; cmdSvMin = 0; prefs.putInt("svmin", svDefaultMin); portENTER_CRITICAL(&sMux); S.svMinDefault = svDefaultMin; portEXIT_CRITICAL(&sMux); lastRadioState = 0; }
  { static int lLed = -1, lSt = -1, lMin = -1; int st = sv.active ? 1 : 0;
    if (lLed != ledEnabled || lSt != st || lMin != svDefaultMin || (sv.active && now - lastRadioState > 10000) || now - lastRadioState > 30000) {
      lLed = ledEnabled; lSt = st; lMin = svDefaultMin; lastRadioState = now;
      uint32_t el = now - sv.start; int rem = sv.active ? (el < sv.dur ? (sv.dur - el) / 1000 : 0) : 0;
      char j[140]; snprintf(j, sizeof j, "{\"led\":\"%s\",\"survey_minutes\":%d,\"survey_state\":\"%s\",\"survey_remaining_s\":%d}", ledEnabled ? "on" : "off", svDefaultMin, st ? "running" : "idle", rem);
      netPublish("state/radio", j, true);
    } }
  if (ledOffAt && (int32_t)(now - ledOffAt) >= 0) { digitalWrite(LED_PIN, LOW); ledOffAt = 0; }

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
    portENTER_CRITICAL(&sMux);
    memmove(&S.pk[1], &S.pk[0], 3 * sizeof(PktRec));
    S.pk[0].ms = now; S.pk[0].rssi = (int8_t)rssi; S.pk[0].res = r; memcpy(S.pk[0].hex, buf, 8); if (S.npk < 4) S.npk++;
    S.lastRssi = rssi;
    portEXIT_CRITICAL(&sMux);
    if (valid) {
      totOK++; winOK++;
      if (lastValidMs) winMaxGap = std::max(winMaxGap, now - lastValidMs);
      lastValidMs = now;
      if (winRssiN < 64) winRssi[winRssiN++] = rssi;
      if (ledEnabled) { digitalWrite(LED_PIN, HIGH); ledOffAt = now + 120; }
      markPending = true;
      // weather snapshot (re-read fields from the raw bytes; decoder-specific for WH65B)
      if (p.decode == decode_wh65b) {
        const uint8_t* b = buf;
        int traw = ((b[3] & 7) << 8) | b[4]; int wsr = b[6] | ((b[3] & 0x10) << 4); int uv = (b[10] << 8) | b[11];
        static const int up[] = {432, 851, 1210, 1570, 2017, 2450, 2761, 3100, 3512, 3918, 4277, 4650, 5029};
        int uvi = 0; while (uvi < 13 && up[uvi] < uv) uvi++;
        float rain = ((b[8] << 8) | b[9]) * 0.254f;
        portENTER_CRITICAL(&sMux);
        S.haveWx = true; S.temp = (traw - 400) * 0.1f; S.hum = b[5]; S.wdir = b[2] | ((b[3] & 0x80) << 1);
        S.wavg = wsr * 0.125f * 0.51f; S.wgust = b[7] * 0.51f; S.rain = rain; S.uvi = uvi;
        S.lux = ((b[12] << 16) | (b[13] << 8) | b[14]) * 0.1f; S.battOk = !((b[3] >> 3) & 1);
        if (prevRain >= 0 && rain > prevRain + 0.05f) S.rainRiseMs = now;
        portEXIT_CRITICAL(&sMux);
        prevRain = rain;
      }
      // slot timeline
      portENTER_CRITICAL(&sMux);
      if (S.anchorMs) {
        int k = (int)((now - S.anchorMs) / 16000.0f + 0.5f);
        int extra = k - 1 - S.missedSince; for (int i = 0; i < extra && i < NSLOT; i++) pushSlot(0);
        if (S.anchorMs && now - S.anchorMs > S.longestGapMs) S.longestGapMs = now - S.anchorMs;
      }
      pushSlot(1); S.anchorMs = now; S.missedSince = 0; S.lastValidMs = now;
      portEXIT_CRITICAL(&sMux);
      if (sv.active) { sv.ok++; int bin = constrain((int)(-rssi + 0.5f), 0, 120); sv.hr[bin]++; sv.maxGap = std::max(sv.maxGap, now - sv.lastValid); sv.lastValid = now; }
    } else { totBad++; winBad++; }
    Serial.printf("RX %lu st=%d rssi=%.0f res=%d(%s) %s %s\n", now, s, rssi, r, FAIL_NAMES[r], hex, fields);
    char j[640];
    if (valid) { snprintf(j, sizeof j, "{%s,\"rssi\":%.0f,\"label\":\"%s\"}", fields, rssi, label); netPublish("wh65b", j); }
    snprintf(j, sizeof j, "{\"rssi\":%.0f,\"valid\":%s,\"fail\":\"%s\",\"hex\":\"%s\",\"profile\":\"%s\",\"since_valid_ms\":%lu,\"label\":\"%s\",\"uptime_s\":%lu}",
      rssi, valid ? "true" : "false", FAIL_NAMES[r], hex, p.name, sinceValid, label, now / 1000);
    netPublish("packet", j);
    lastPktMs = now;
    radio.startReceive();
  }
  tickSlots(now);

  // instantaneous RSSI every 50 ms while idle -> 250 ms peak bins for the channel graph
  if (now - lastSample >= 50 && now - lastPktMs > 100) {
    lastSample = now;
    int8_t v = (int8_t)radio.getRSSI(false);
    if (v > binMax) binMax = v;
    if (now - lastNoise >= 500) {
      lastNoise = now;
      if (winNoiseN < 128) winNoise[winNoiseN++] = v;
      noiseRing[noiseRingPos] = v; noiseRingPos = (noiseRingPos + 1) % 40; if (noiseRingN < 40) noiseRingN++;
      if (sv.active) { sv.hn[constrain(-v, 0, 120)]++; sv.nn++; }
    }
  }
  if (now - lastBin >= 250) {
    lastBin = now;
    portENTER_CRITICAL(&sMux);
    S.chan[S.chanHead] = binMax; S.chanMark[S.chanHead] = markPending; S.chanHead = (S.chanHead + 1) % NCHAN;
    portEXIT_CRITICAL(&sMux);
    binMax = -127; markPending = false;
  }
  if (now - lastNoiseCalc >= 1000 && noiseRingN) {
    lastNoiseCalc = now; float tmp[40]; memcpy(tmp, noiseRing, sizeof tmp); float m = median(tmp, noiseRingN);
    portENTER_CRITICAL(&sMux); S.noise = m; portEXIT_CRITICAL(&sMux);
  }
  if (sv.active) {
    if (now - sv.start >= sv.dur) finishSurvey(now, true);
    else if (now - lastSv >= 1000) { lastSv = now; updateSurveyLive(now); }
  }
  if (now - lastStat >= 60000) { lastStat = now; publishStats(); }
}
