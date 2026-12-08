# Backlog

- **Configurable firmware for others**: Wi-Fi/MQTT/station-id/profiles set without recompiling (captive portal, web UI or ESPHome-style config);
  device catalogue beyond WH65B; LoRa forwarding mode (receive FSK, forward over LoRa on 869.4-869.65 MHz to a home node, respecting EU duty cycle);
  publish as open source.
- **OTA from a release**: today OTA is ArduinoOTA from a PC on the LAN (`pio run -e ota`). Add HTTP update from GitHub releases
  (check-for-update command over MQTT, version in stats), so users without PlatformIO can update.
- **UI ideas**: show survey history with timestamps (needs NTP), unit switch (m/s, km/h, mph; C/F) on a long press of the Weather page,
  per-profile quick switch from the button, survey comparison chart, battery/solar sensor page for the station.
- **Survey over MQTT/HA**: expose survey results as a Home Assistant sensor with history, and a "start survey" button entity.
