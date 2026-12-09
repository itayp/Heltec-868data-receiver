// OLED + PRG-button UI (core 0, low priority). Reads a snapshot of shared state; never touches the radio.
#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>
#include <Preferences.h>
#include <WiFi.h>
#include <math.h>
#include "pins.h"
#include "shared.h"
#include "state.h"
#include "decoders.h"

static U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, OLED_RST, OLED_SCL, OLED_SDA);
static const int NPAGES = 6;
static int page = 0;
static bool screenOn = true;
static int timeoutS = 120, prevTimeoutS = 120, contrast = 120;   // timeoutS 0 = always on
static const char* const PAGE_NAMES[] = {"Weather", "Reception", "Channel", "Survey", "Packets", "System"};
static uint32_t lastPress = 0, toastUntil = 0;
static char toast[24];
static bool showCard = false; static uint32_t seenSvDone = 0;
static Preferences uprefs;
volatile int uiTimeoutS = 120, uiContrast = 120;
static const uint8_t* const F_BIG = u8g2_font_logisoso24_tn;

static void T(int x, int y, const uint8_t* font, const char* s) { u8g2.setFont(font); u8g2.drawStr(x, y, s); }
static void Tf(int x, int y, const uint8_t* font, const char* fmt, ...) {
  char b[48]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); T(x, y, font, b);
}
static int tw(const uint8_t* font, const char* s) { u8g2.setFont(font); return u8g2.getStrWidth(s); }

static void header(const char* title, int pg, const Snap& s) {
  Tf(0, 5, u8g2_font_4x6_tf, "%s", title);
  char b[8]; snprintf(b, sizeof b, "%d/%d", pg + 1, NPAGES);
  T(128 - tw(u8g2_font_4x6_tf, b), 5, u8g2_font_4x6_tf, b);
}
static void sun(int x, int y) {
  u8g2.drawDisc(x + 8, y + 8, 4);
  for (int k = 0; k < 8; k++) { float a = k * 0.7854f; u8g2.drawLine(x + 8 + 6 * cosf(a), y + 8 + 6 * sinf(a), x + 8 + 8 * cosf(a), y + 8 + 8 * sinf(a)); }
}
static void moon(int x, int y) { u8g2.drawDisc(x + 8, y + 8, 7); u8g2.setDrawColor(0); u8g2.drawDisc(x + 12, y + 6, 6); u8g2.setDrawColor(1); }
static void cloud(int x, int y) { u8g2.drawDisc(x + 5, y + 10, 4); u8g2.drawDisc(x + 10, y + 8, 5); u8g2.drawDisc(x + 14, y + 11, 3); u8g2.drawBox(x + 5, y + 10, 10, 4); }
static void drops(int x, int y) { for (int i = 0; i < 3; i++) { int dx = x + i * 5; u8g2.drawTriangle(dx + 2, y + 2 * (i & 1), dx, y + 5 + 2 * (i & 1), dx + 4, y + 5 + 2 * (i & 1)); u8g2.drawDisc(dx + 2, y + 6 + 2 * (i & 1), 1); } }
static void star(int cx, int cy, int r, bool filled) {
  float p[10][2];
  for (int i = 0; i < 10; i++) { float a = -1.5708f + i * 0.62832f; float rr = (i & 1) ? r * 0.42f : r; p[i][0] = cx + rr * cosf(a); p[i][1] = cy + rr * sinf(a); }
  if (filled) { for (int i = 0; i < 10; i += 2) u8g2.drawTriangle(cx, cy, p[i][0], p[i][1], p[(i + 1) % 10][0], p[(i + 1) % 10][1]);
                for (int i = 1; i < 10; i += 2) u8g2.drawTriangle(cx, cy, p[i][0], p[i][1], p[(i + 1) % 10][0], p[(i + 1) % 10][1]); }
  else for (int i = 0; i < 10; i++) u8g2.drawLine(p[i][0], p[i][1], p[(i + 1) % 10][0], p[(i + 1) % 10][1]);
}
static void stars(int x, int y, int n) { for (int i = 0; i < 5; i++) star(x + 7 + i * 15, y + 7, 7, i < n); }
static int rssiX(float r, int w) { return constrain((int)((r + 110) * w / 80.0f), 0, w); }

static void pageWeather(const Snap& s) {
  header("WEATHER", 0, s);
  if (!s.haveWx) { if (!s.wxCapable) { T(0, 30, u8g2_font_helvB10_tr, "raw sniffer"); T(0, 44, u8g2_font_6x10_tf, "no weather decoder"); T(0, 56, u8g2_font_6x10_tf, "see Packets page"); return; }
    T(0, 36, u8g2_font_helvB10_tr, "waiting for"); char w[24]; snprintf(w, sizeof w, "%.8s packet...", s.devName); T(0, 50, u8g2_font_helvB10_tr, w); return; }
  uint32_t age = s.lastValidMs ? (s.now - s.lastValidMs) / 1000 : 999;
  Tf(0, 5 + 0, u8g2_font_4x6_tf, "");
  char b[32]; snprintf(b, sizeof b, "%lus ago", (unsigned long)age); T(64, 5, u8g2_font_4x6_tf, b);
  snprintf(b, sizeof b, "%.1f", s.temp); T(0, 32, F_BIG, b); int w = tw(F_BIG, b);
  u8g2.drawCircle(w + 5, 11, 1); T(w + 9, 21, u8g2_font_helvB10_tr, "C");
  Tf(0, 45, u8g2_font_helvB10_tr, "RH %u%%", s.hum);
  // sun / moon / cloud from lux, rain drops if the rain counter rose in the last hour
  if (s.lux < 5) moon(60, 31); else if (s.lux < 800) cloud(60, 31); else sun(60, 31);
  if (s.rainRiseMs && s.now - s.rainRiseMs < 3600000UL) drops(60, 49);
  // compass
  const int cx = 105, cy = 30, r = 18;
  u8g2.drawCircle(cx, cy, r);
  for (int k = 0; k < 4; k++) { float a = k * 1.5708f; u8g2.drawLine(cx + (r - 3) * sinf(a), cy - (r - 3) * cosf(a), cx + r * sinf(a), cy - r * cosf(a)); }
  T(cx - 2, 10, u8g2_font_4x6_tf, "N");
  float a = s.wdir * 0.017453f, dx = sinf(a), dy = -cosf(a);
  int tx = cx + dx * (r - 3), ty = cy + dy * (r - 3);
  u8g2.drawLine(cx - dx * 5, cy - dy * 5, tx, ty);
  float bx = tx - dx * 6, by = ty - dy * 6;
  u8g2.drawTriangle(tx, ty, bx - dy * 3, by + dx * 3, bx + dy * 3, by - dx * 3);
  snprintf(b, sizeof b, "%d", s.wdir); T(cx - tw(u8g2_font_4x6_tf, b) / 2, cy + r + 8, u8g2_font_4x6_tf, b);
  Tf(0, 56, u8g2_font_6x10_tf, "W %.1f g%.1f m/s", s.wavg, s.wgust);
  Tf(0, 63, u8g2_font_5x7_tf, "R%.1fmm UV%d %.0flx%s", s.rain, s.uvi, s.lux, s.battOk ? "" : " BAT!");
}

static void pageReception(const Snap& s) {
  char hd[40]; snprintf(hd, sizeof hd, "RX %.14s", s.label[0] ? s.label : "(no label)"); header(hd, 1, s);
  int hit = 0, n = s.nslots; for (int i = 0; i < n; i++) hit += s.slots[i];
  int pct = n ? hit * 100 / n : 0; if (n < 3) pct = -1;
  char b[24]; if (pct >= 0) snprintf(b, sizeof b, "%d%%", pct); else snprintf(b, sizeof b, "--");
  T(0, 33, F_BIG, b); if (n) Tf(0, 40, u8g2_font_4x6_tf, "%% of %d slots", n); else T(0, 40, u8g2_font_4x6_tf, "collecting...");
  // right column: RSSI bar with noise marker, numbers
  bool haveR = s.lastValidMs != 0;
  Tf(66, 15, u8g2_font_6x10_tf, haveR ? "%.0f dBm" : "-- dBm", s.lastRssi);
  u8g2.drawFrame(66, 18, 62, 8);
  if (haveR) u8g2.drawBox(67, 19, rssiX(s.lastRssi, 60), 6);
  int nx = 67 + rssiX(s.noise, 60); u8g2.drawVLine(nx, 16, 12);
  float margin = s.lastRssi - s.noise;
  if (haveR) Tf(66, 38, u8g2_font_6x10_tf, "NF%.0f M%+.0f", s.noise, margin); else Tf(66, 38, u8g2_font_6x10_tf, "NF%.0f", s.noise);
  // timeline: newest on the right
  for (int i = 0; i < NSLOT; i++) {
    int x = 4 + i * 3; int idx = i - (NSLOT - n);
    if (idx < 0) { u8g2.drawPixel(x + 1, 50); continue; }
    if (s.slots[idx]) u8g2.drawBox(x, 43, 2, 8); else u8g2.drawFrame(x, 43, 2, 8);
  }
  if (!s.anchorMs) Tf(0, 63, u8g2_font_6x10_tf, "no packet yet");
  else {
    int32_t next = (int32_t)(s.anchorMs + (s.missedSince + 1) * 16000UL) - (int32_t)s.now;
    if (next >= 0) Tf(0, 63, u8g2_font_6x10_tf, "next in %lds", (long)((next + 500) / 1000));
    else Tf(0, 63, u8g2_font_6x10_tf, "late %lds", (long)(-next / 1000));
    Tf(78, 63, u8g2_font_6x10_tf, "gap<=%lus", (unsigned long)(s.longestGapMs / 1000));
  }
}

static void pageChannel(const Snap& s) {
  char hd[40]; int8_t nowv = s.chan[(s.chanHead + NCHAN - 1) % NCHAN];
  snprintf(hd, sizeof hd, "CHANNEL %d dBm, 32 s", nowv); header(hd, 2, s);
  for (int dB = -90; dB <= -50; dB += 20) { int y = 55 - (dB + 110) * 46 / 80; for (int x = 0; x < 128; x += 4) u8g2.drawPixel(x, y); }
  int py = -1;
  for (int i = 0; i < NCHAN; i++) {
    int idx = (s.chanHead + i) % NCHAN; int8_t raw = s.chan[idx];
    if (raw == 0) { py = -1; continue; }  // not sampled yet
    int v = constrain((int)raw, -110, -30); int y = 55 - (v + 110) * 46 / 80;
    if (py >= 0) u8g2.drawLine(i - 1, py, i, y); else u8g2.drawPixel(i, y);
    py = y;
    if (s.chanMark[idx]) { u8g2.drawVLine(i, 58, 4); u8g2.drawPixel(i - 1, 61); u8g2.drawPixel(i + 1, 61); }
  }
  T(0, 63, u8g2_font_4x6_tf, "-110"); T(104, 63, u8g2_font_4x6_tf, "-30dBm");
  T(38, 63, u8g2_font_4x6_tf, "ticks=valid");
}

static void mmss(char* b, size_t n, uint32_t ms) { uint32_t s = ms / 1000; snprintf(b, n, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60)); }
static void pageSurvey(const Snap& s, bool card) {
  header("SITE SURVEY", 3, s);
  if (s.svState == 1) {
    uint32_t el = s.now - s.svStart; uint32_t left = el < s.svDur ? s.svDur - el : 0;
    char b[16]; mmss(b, sizeof b, left); T(0, 32, F_BIG, b);
    int pct = min(100, s.svOk * 100 / max<int>(1, s.svExpected)); Tf(78, 20, u8g2_font_helvB10_tr, "%d%%", pct);
    Tf(78, 31, u8g2_font_6x10_tf, "%u/%u ok", s.svOk, s.svExpected);
    if (s.svOk) Tf(0, 44, u8g2_font_6x10_tf, "med %d dBm  nf %d", s.svMedRssi, s.svMedNoise); else Tf(0, 44, u8g2_font_6x10_tf, "med -- dBm  nf %d", s.svMedNoise);
    u8g2.drawFrame(0, 49, 128, 6); u8g2.drawBox(1, 50, min<uint32_t>(126, el * 126 / max<uint32_t>(1, s.svDur)), 4);
    Tf(0, 63, u8g2_font_4x6_tf, "gap %lus  %.18s   hold: cancel", (unsigned long)(s.svGapMs / 1000), s.label);
  } else if (card && s.nres) {
    const SurveyResult& r = s.res[0];
    stars(2, 8, r.stars);
    Tf(0, 33, u8g2_font_helvB10_tr, "%u%% success", r.pct);
    Tf(0, 44, u8g2_font_6x10_tf, "RSSI %d margin %+d", r.rssi, r.margin);
    Tf(0, 54, u8g2_font_6x10_tf, "gap %us  %u min", r.gapS, r.mins);
    Tf(0, 63, u8g2_font_4x6_tf, "%.20s    press: next", r.label[0] ? r.label : "(no label)");
  } else {
    if (!s.nres) { T(0, 24, u8g2_font_6x10_tf, "No surveys yet."); }
    else for (int i = 0; i < s.nres; i++) {
      const SurveyResult& r = s.res[i]; char row[32];
      snprintf(row, sizeof row, "%-10.10s %3u%% %u*", r.label[0] ? r.label : "-", r.pct, r.stars);
      T(0, 16 + i * 9, u8g2_font_6x10_tf, row);
    }
    Tf(0, 63, u8g2_font_4x6_tf, "hold button: start %d min test", s.svMinDefault ? s.svMinDefault : 10);
  }
}

static void pagePackets(const Snap& s) {
  header("LAST PACKETS", 4, s);
  if (!s.npk) { T(0, 30, u8g2_font_6x10_tf, "none yet"); return; }
  static const char* nm[] = {"OK", "FAM", "CRC", "SHT", "RAW"};
  static const int map[] = {0, 1, 2, 3, 4};
  for (int i = 0; i < s.npk; i++) {
    const PktRec& p = s.pk[i]; unsigned long age = min<unsigned long>(999, (s.now - p.ms) / 1000);
    char hx[20]; for (int k = 0; k < 4; k++) sprintf(hx + 2 * k, "%02x", p.hex[k]);
    char row[40]; snprintf(row, sizeof row, "%3lus %4d %-3s %.7s", age, p.rssi, nm[map[min<int>(p.res, 4)]], hx);
    T(0, 19 + i * 13, u8g2_font_6x10_tf, row);
  }
}

static void pageSystem(const Snap& s, uint32_t now) {
  header("SYSTEM", 5, s);
  char b[40];
  if (WiFi.status() == WL_CONNECTED) snprintf(b, sizeof b, "WiFi %d %s", WiFi.RSSI(), WiFi.localIP().toString().c_str()); else snprintf(b, sizeof b, "WiFi: not connected");
  if (apOn && WiFi.status() != WL_CONNECTED) snprintf(b, sizeof b, "AP %s", apName);
  T(0, 14, u8g2_font_5x7_tf, b);
  snprintf(b, sizeof b, "MQTT %s", mqttUp ? "connected" : "down"); T(0, 22, u8g2_font_5x7_tf, b);
  uint32_t u = now / 1000; snprintf(b, sizeof b, "up %lud %02lu:%02lu:%02lu  fw %s", u / 86400, u / 3600 % 24, u / 60 % 60, u % 60, FW_VERSION); T(0, 30, u8g2_font_5x7_tf, b);
  snprintf(b, sizeof b, "label %.24s", s.label[0] ? s.label : "-"); T(0, 38, u8g2_font_5x7_tf, b);
  snprintf(b, sizeof b, "prof %s  LED %s", s.profile, s.ledOn ? "on" : "off"); T(0, 46, u8g2_font_5x7_tf, b);
  snprintf(b, sizeof b, "id %s", chipId); T(0, 54, u8g2_font_5x7_tf, b);
  if (timeoutS == 0) T(0, 62, u8g2_font_5x7_tf, "scr always on (hold)");
  else if (timeoutS % 60 == 0) Tf(0, 62, u8g2_font_5x7_tf, "scr off after %dm (hold)", timeoutS / 60);
  else Tf(0, 62, u8g2_font_5x7_tf, "scr off after %ds (hold)", timeoutS);
}

static void render(const Snap& s, int pg, bool card) {
  u8g2.clearBuffer();
  switch (pg) {
    case 0: pageWeather(s); break; case 1: pageReception(s); break; case 2: pageChannel(s); break;
    case 3: pageSurvey(s, card); break; case 4: pagePackets(s); break; default: pageSystem(s, s.now); break;
  }
  if (apOn && (millis() / 4000) % 2 == 0) {   // setup AP banner, 4 s on / 4 s off
    u8g2.setDrawColor(0); u8g2.drawBox(0, 40, 128, 24); u8g2.setDrawColor(1); u8g2.drawFrame(0, 40, 128, 24);
    u8g2.setFont(u8g2_font_6x10_tf); u8g2.drawStr(3, 51, apName); u8g2.drawStr(3, 62, "http://192.168.4.1");
  }
  if (millis() < toastUntil) { u8g2.setDrawColor(1); u8g2.drawBox(0, 53, 128, 11); u8g2.setDrawColor(0); u8g2.setFont(u8g2_font_6x10_tf); u8g2.drawStr(4, 62, toast); u8g2.setDrawColor(1); }
}

static void dumpAscii(const char* name) {
  const uint8_t* p = u8g2.getBufferPtr();
  Serial.printf("# ---- screen %s ----\n", name);
  char line[128 * 3 + 4];
  for (int y = 0; y < 64; y += 2) {
    int n = 0;
    for (int x = 0; x < 128; x++) {
      bool t = (p[(y >> 3) * 128 + x] >> (y & 7)) & 1, b = (p[((y + 1) >> 3) * 128 + x] >> ((y + 1) & 7)) & 1;
      const char* g = t && b ? "\xE2\x96\x88" : t ? "\xE2\x96\x80" : b ? "\xE2\x96\x84" : " ";
      for (const char* c = g; *c; c++) line[n++] = *c;
    }
    line[n] = 0; Serial.println(line);
  }
}

// publishes the raw 1024-byte SSD1306 framebuffer, base64: byte i = column (i % 128) of 8-pixel page (i / 128), bit0 = top pixel
static void screenshot() {
  static const char* B = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const uint8_t* p = u8g2.getBufferPtr(); static char out[1400]; int n = 0;
  for (int i = 0; i < 1024; i += 3) {
    uint32_t v = p[i] << 16 | (i + 1 < 1024 ? p[i + 1] << 8 : 0) | (i + 2 < 1024 ? p[i + 2] : 0);
    out[n++] = B[v >> 18 & 63]; out[n++] = B[v >> 12 & 63]; out[n++] = i + 1 < 1024 ? B[v >> 6 & 63] : '='; out[n++] = i + 2 < 1024 ? B[v & 63] : '=';
  }
  out[n] = 0; netPublish("screenshot", out);
}
static void say(const char* m) { strlcpy(toast, m, sizeof toast); toastUntil = millis() + 1500; }
// "off" = blank frame (all pixels dark, no burn-in). setPowerSave(0) did not bring the panel back on this board.
static void screenOff() { u8g2.clearBuffer(); u8g2.sendBuffer(); screenOn = false; }
static void wake() { screenOn = true; lastPress = millis(); }

static void longPress(const Snap& s) {
  switch (page) {
    case 3:
      cmdSurveyLabel[0] = 0; cmdSurveyMin = s.svState == 1 ? -1 : 0; cmdSurveyFlag = true;
      say(s.svState == 1 ? "survey cancelled" : "survey started"); showCard = false; break;
    case 5:
      if (timeoutS) { prevTimeoutS = timeoutS; timeoutS = 0; } else timeoutS = prevTimeoutS ? prevTimeoutS : 120;
      uprefs.putInt("timeout", timeoutS); uiTimeoutS = timeoutS; if (timeoutS) uprefs.putInt("prevto", timeoutS);
      say(timeoutS ? "screen auto-off" : "screen always on"); break;
    default: say("(no action here)"); break;
  }
}

static Snap demo(int variant) {
  Snap d; memset(&d, 0, sizeof d);
  d.now = 123456; d.haveWx = true; d.temp = 5.5f; d.hum = 94; d.wdir = 167; d.wavg = 1.3f; d.wgust = 2.0f; d.rain = 3827.8f; d.uvi = 1; d.lux = 12000; d.battOk = true;
  d.lastValidMs = d.now - 7000; d.rainRiseMs = d.now - 1000; d.lastRssi = -54; d.noise = -78;
  d.nslots = 40; for (int i = 0; i < 40; i++) d.slots[i] = (i % 5) != 3; d.anchorMs = d.lastValidMs; d.longestGapMs = 48000;
  for (int i = 0; i < NCHAN; i++) { d.chan[i] = -95 + (i * 7) % 6; if (i % 29 == 10) { d.chan[i] = -48; } if (i % 16 == 3) { d.chan[i] = -54; d.chanMark[i] = 1; } }
  d.npk = 4; for (int i = 0; i < 4; i++) { d.pk[i].ms = d.now - 16000 * (i + 1); d.pk[i].rssi = -54 - i; d.pk[i].res = i == 2 ? 2 : 0; for (int k = 0; k < 8; k++) d.pk[i].hex[k] = 0x24 + k * 17; }
  strcpy(d.label, "attic-29cm-plane"); strcpy(d.profile, "wh65b");
  d.nres = 5; const char* lb[] = {"attic-29cm", "hall", "window-N", "garage", "kitchen"}; for (int i = 0; i < 5; i++) { strcpy(d.res[i].label, lb[i]); d.res[i].pct = 91 - i * 14; d.res[i].stars = 5 - i; d.res[i].rssi = -54; d.res[i].margin = 24 - i * 3; d.res[i].mins = 10; d.res[i].gapS = 32; }
  if (variant == 1) { d.svState = 1; d.svStart = 0; d.svDur = 600000; d.now = 241000; d.svOk = 12; d.svExpected = 15; d.svMedRssi = -55; d.svMedNoise = -78; d.svGapMs = 32000; }
  return d;
}

static void uiTask(void*) {
  pinMode(VEXT_PIN, OUTPUT); digitalWrite(VEXT_PIN, LOW); delay(100);
  pinMode(BTN_PIN, INPUT_PULLUP);
  u8g2.begin(); u8g2.setBusClock(400000); 
  uprefs.begin("ui", false); timeoutS = uprefs.getInt("timeout", 120); prevTimeoutS = uprefs.getInt("prevto", 120); contrast = uprefs.getInt("contrast", 120);
  uiTimeoutS = timeoutS; uiContrast = contrast;
  u8g2.setContrast(contrast);
  u8g2.clearBuffer();
  { char fw[16]; snprintf(fw, sizeof fw, "fw %s", FW_VERSION);
    u8g2.setFont(u8g2_font_helvB14_tr); u8g2.drawStr((128 - u8g2.getStrWidth("SubGig")) / 2, 26, "SubGig");
    u8g2.setFont(u8g2_font_6x10_tf); u8g2.drawStr((128 - u8g2.getStrWidth("Sniffer")) / 2, 40, "Sniffer");
    u8g2.drawStr((128 - u8g2.getStrWidth(fw)) / 2, 50, fw); u8g2.setFont(u8g2_font_4x6_tf); u8g2.drawStr(10, 62, "hold PRG 5s: Wi-Fi setup"); }
  u8g2.sendBuffer();
  lastPress = millis();
  // setup window: hold PRG for 5 s within ~8 s after boot (press it AFTER reset; holding it during reset enters ROM download mode)
  { uint32_t t0 = millis(), held = 0;
    while (millis() - t0 < 8000) {
      if (digitalRead(BTN_PIN) == LOW) { if (!held) held = millis(); if (millis() - held >= 5000) { cmdSetup = true; Serial.println("# setup requested by button"); break; }
        u8g2.drawBox(10, 63, (millis() - held) * 108 / 5000, 1); u8g2.sendBuffer(); }
      else held = 0;
      vTaskDelay(20 / portTICK_PERIOD_MS);
    } }
  // boot layout check: render every page with demo data and dump it as ASCII art on serial
  for (int pg = 0; pg < NPAGES; pg++) {
    Snap d = demo(0); render(d, pg, false); char nmb[16]; snprintf(nmb, sizeof nmb, "page%d", pg + 1); dumpAscii(nmb);
    vTaskDelay(20 / portTICK_PERIOD_MS);
  }
  { Snap d = demo(1); render(d, 3, false); dumpAscii("page4-running"); Snap e = demo(0); render(e, 3, true); dumpAscii("page4-card"); }
  Serial.println("# ui ready");
  uint32_t lastRender = 0, downAt = 0; bool down = false, longDone = false, wakeOnly = false;
  for (;;) {
    uint32_t now = millis();
    bool pressed = digitalRead(BTN_PIN) == LOW;
    if (pressed && !down) { down = true; downAt = now; longDone = false; wakeOnly = !screenOn; wake(); Serial.println("# btn down"); }
    if (down && pressed && !longDone && !wakeOnly && now - downAt > 800) { Snap s; portENTER_CRITICAL(&sMux); s = S; portEXIT_CRITICAL(&sMux); longPress(s); longDone = true; lastRender = 0; Serial.printf("# btn long page %d\n", page + 1); }
    if (down && !pressed) {
      down = false;
      if (!longDone && !wakeOnly && now - downAt > 30) { page = (page + 1) % NPAGES; showCard = false; lastRender = 0; Serial.printf("# btn short -> page %d\n", page + 1); }
      lastPress = now;
    }
    if (cmdDisplay) {
      int c = cmdDisplay; cmdDisplay = 0;
      if (c == 1) { wake(); } else if (c == 2) { screenOff(); } else if (c == 3) { Snap s; portENTER_CRITICAL(&sMux); s = S; portEXIT_CRITICAL(&sMux); s.now = millis(); render(s, page, showCard); dumpAscii("current"); } else if (c == 4) { screenshot(); }
    }
    if (cmdContrast >= 0) { contrast = cmdContrast; uiContrast = contrast; cmdContrast = -1; u8g2.setContrast(contrast); uprefs.putInt("contrast", contrast); }
    if (cmdTimeout >= 0) { timeoutS = constrain((int)cmdTimeout, 0, 3600); uiTimeoutS = timeoutS; cmdTimeout = -1; uprefs.putInt("timeout", timeoutS); if (timeoutS) { prevTimeoutS = timeoutS; uprefs.putInt("prevto", timeoutS); } lastPress = millis(); }
    if (cmdPage >= 0) { page = cmdPage % NPAGES; cmdPage = -1; showCard = false; lastRender = 0; Serial.printf("# page -> %d\n", page + 1); }
    if (screenOn && timeoutS > 0 && (int32_t)(now - lastPress) > timeoutS * 1000 && !down) { screenOff(); Serial.println("# screen off"); }
    { static int lp = -1, lt = -1, lc = -1; static bool lo = false; static uint32_t lastPub = 0;
      if (lp != page || lt != timeoutS || lc != contrast || lo != screenOn || now - lastPub > 30000) {
        lp = page; lt = timeoutS; lc = contrast; lo = screenOn; lastPub = now;
        char m[120]; snprintf(m, sizeof m, "{\"on\":\"%s\",\"page\":\"%s\",\"page_no\":%d,\"timeout\":%d,\"contrast\":%d}", screenOn ? "on" : "off", PAGE_NAMES[page], page + 1, timeoutS, contrast);
        netPublish("state/screen", m, true);
      } }
    if (screenOn && (now - lastRender >= 250 || lastRender == 0)) {
      lastRender = now;
      Snap s; portENTER_CRITICAL(&sMux); s = S; portEXIT_CRITICAL(&sMux); s.now = now;
      if (s.svDone != seenSvDone) { seenSvDone = s.svDone; if (!showCard || page != 3) { page = 3; showCard = true; wake(); say("survey finished"); } }
      render(s, page, showCard);
      u8g2.sendBuffer();
    }
    vTaskDelay(10 / portTICK_PERIOD_MS);
  }
}

void uiStart() { xTaskCreatePinnedToCore(uiTask, "ui", 12288, nullptr, 0, nullptr, 0); }
