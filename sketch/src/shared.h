#pragma once
#include <Arduino.h>
#define FW_VERSION "0.5.0"
struct Msg { char topic[96]; char payload[1400]; bool retain; };
extern QueueHandle_t netQueue;          // radio -> net: messages to publish
extern char chipId[16];                 // 12 hex chars
extern char baseTopic[48];              // subgig/<chipId>
extern volatile bool cmdReboot;         // net -> radio: commands
extern volatile int cmdProfile;         // -1 none
extern volatile bool cmdLabel;
extern char cmdLabelText[48];
extern char label[48];                  // current label (owned by radio task)
extern volatile bool netUp, mqttUp;     // status for stats
void netStart();                        // starts the network task (never blocks radio)
bool netPublish(const char* sub, const char* payload, bool retain = false);  // enqueue, drops if full

// ---- commands from net/UI tasks to the radio task (radio task applies them) ----
extern volatile int cmdLed;             // -1 none, 0 off, 1 on
extern volatile bool cmdSurveyFlag;     // start (minutes>0) or stop (minutes<0) a site survey
extern volatile int cmdSurveyMin;
extern char cmdSurveyLabel[20];
// ---- commands to the UI task ----
extern volatile int cmdDisplay;         // 0 none, 1 wake/on, 2 off, 3 serial ASCII dump of current page
extern volatile int cmdPage;            // -1 none, else page index 0..5
extern volatile int cmdContrast;        // -1 none, else 0..255
extern volatile int cmdTimeout;         // -1 none, else screen timeout seconds (0 = always on)
extern volatile int cmdSvMin;           // 0 none, else default survey minutes (1..60)
