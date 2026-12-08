#pragma once
// Heltec WiFi LoRa 32 V4 (SX1262 + FEM). Verified against Meshtastic variants/esp32s3/heltec_v4/variant.h
#define LORA_NSS 8
#define LORA_DIO1 14
#define LORA_RST 12
#define LORA_BUSY 13
#define LORA_SCK 9
#define LORA_MISO 11
#define LORA_MOSI 10
#define FEM_POWER 7   // VFEM_Ctrl: LDO powering the FEM (V4.2 GC1109 and V4.3 KCT8103L), HIGH = on
#define FEM_CSD 2     // FEM chip enable, HIGH = on
#define FEM_CTX 5     // V4.3 KCT8103L only: LOW = RX LNA mode, HIGH = RX bypass. Unused on V4.2.
#define TCXO_V 1.8f
#define LED_PIN 35     // white LED (Meshtastic heltec_v4 pins_arduino.h: LED = 35)
#define VEXT_PIN 36    // active low: powers OLED
#define OLED_SDA 17
#define OLED_SCL 18
#define OLED_RST 21
#define BTN_PIN 0      // PRG button, active low
// RX/TX path select comes from SX1262 DIO2 (setDio2AsRfSwitch). GPIO46 (GC1109 PA mode) is only for TX, left unused.
