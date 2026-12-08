#pragma once
#include <Arduino.h>
#define FW_VERSION "0.2.0"
struct Msg { char topic[96]; char payload[640]; bool retain; };
extern QueueHandle_t netQueue;          // radio -> net: messages to publish
extern char chipId[16];                 // 12 hex chars
extern char baseTopic[48];              // heltec-wh65b/<chipId>
extern volatile bool cmdReboot;         // net -> radio: commands
extern volatile int cmdProfile;         // -1 none
extern volatile bool cmdLabel;
extern char cmdLabelText[48];
extern char label[48];                  // current label (owned by radio task)
extern volatile bool netUp, mqttUp;     // status for stats
void netStart();                        // starts the network task (never blocks radio)
bool netPublish(const char* sub, const char* payload, bool retain = false);  // enqueue, drops if full
