#pragma once
#include <Arduino.h>
#define FW_VERSION "0.6.0"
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
// ---- setup / web (fw 0.6) ----
extern volatile bool cmdSetup;          // open the setup AP now (button hold, MQTT set/setup portal, web)
extern volatile bool apOn;              // setup AP currently active
extern char apName[24];                 // AP SSID (SubGig-Setup-XXXX)
extern volatile int curProfile;         // active radio profile index (set by radio task; net task follows it for HA discovery)
extern volatile int uiTimeoutS, uiContrast;  // mirrored by the UI task for the web page
extern uint32_t totOK, totBad, totAll;  // radio counters (read-only elsewhere)
