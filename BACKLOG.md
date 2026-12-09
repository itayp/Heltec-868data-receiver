# Backlog

- **Configurable firmware for others**: DONE in fw 0.6.0, phases A (NVS settings, setup AP + captive portal, web UI) and B (device catalogue, `raw` profile, README "Adding a device").
  Phase C, LoRa forwarding mode (receive FSK, forward over LoRa on 869.4-869.65 MHz to a home node, respecting EU duty cycle): design only, see [docs/lora-forwarding.md](docs/lora-forwarding.md); needs a second board to build and test.
  Still open: publish as open source (release notes, CI build), more real devices in the catalogue, optional WPA2 password for the setup AP, Wi-Fi network picker polish.
- **OTA from a release**: today OTA is ArduinoOTA from a PC on the LAN (`pio run -e ota`). Add HTTP update from GitHub releases
  (check-for-update command over MQTT, version in stats), so users without PlatformIO can update.
- **UI ideas**: show survey history with timestamps (needs NTP), unit switch (m/s, km/h, mph; C/F) on a long press of the Weather page,
  per-profile quick switch from the button, survey comparison chart, battery/solar sensor page for the station.
