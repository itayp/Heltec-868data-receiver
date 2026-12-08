# Backlog

- **Configurable firmware for others**: Wi-Fi/MQTT/station-id/profiles set without recompiling (captive portal, web UI or ESPHome-style config);
  device catalogue beyond WH65B; LoRa forwarding mode (receive FSK, forward over LoRa on 869.4-869.65 MHz to a home node, respecting EU duty cycle);
  publish as open source.
- **OLED status screen** (built-in 128x64 SSD1306; Vext GPIO 36 active-low powers it, I2C SDA 17 / SCL 18, RST 21 — verify for V4):
  last reading (temp, humidity, wind), last-packet age, success % (10 min), RSSI median, noise floor, Wi-Fi/MQTT state, label, IP.
  PRG button cycles pages; screen auto-off after a timeout to avoid OLED burn-in, button wakes it.
  Useful for site/antenna tests without a laptop.
- **OTA from a release**: today OTA is ArduinoOTA from a PC on the LAN (`pio run -e ota`). Add HTTP update from GitHub releases
  (check-for-update command over MQTT, version in stats), so users without PlatformIO can update.
