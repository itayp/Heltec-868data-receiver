#pragma once
#include <Arduino.h>
// State the radio task publishes for the UI task (copied under a short spinlock).
struct SurveyResult { char label[20]; uint8_t pct; int8_t rssi; int8_t margin; uint8_t stars; uint8_t mins; uint16_t gapS; };
struct PktRec { uint32_t ms; int8_t rssi; uint8_t res; uint8_t hex[8]; };
#define NSLOT 40
#define NCHAN 128
struct Snap {
  uint32_t now;
  bool haveWx; float temp; uint8_t hum; int wdir; float wavg, wgust, rain; int uvi; float lux; bool battOk;
  uint32_t lastValidMs, rainRiseMs;
  float lastRssi, noise;                 // noise = median instant RSSI (last ~20 s)
  uint8_t slots[NSLOT]; uint8_t nslots;  // 1 = valid packet in that 16 s slot, 0 = missed; [0]=oldest
  uint32_t anchorMs; uint8_t missedSince;
  uint32_t longestGapMs;
  int8_t chan[NCHAN]; uint8_t chanMark[NCHAN]; int chanHead;  // chanHead = oldest sample
  PktRec pk[4]; uint8_t npk;             // pk[0] newest
  uint8_t svState;                       // 0 idle, 1 running, 2 just finished
  uint32_t svStart, svDur; uint16_t svOk, svExpected; int8_t svMedRssi, svMedNoise; uint32_t svGapMs;
  SurveyResult res[5]; uint8_t nres;     // res[0] newest
  uint32_t svDone;                       // counter, increments at each finished survey
  char label[48]; char profile[16]; char devName[16]; bool wxCapable;
  bool ledOn; uint8_t svMinDefault;
};
extern Snap S;
extern portMUX_TYPE sMux;
