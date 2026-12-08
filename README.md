# Heltec-868data-receiver

Heltec WiFi LoRa 32 V4 (ESP32-S3 + SX1262) receiving a Fine Offset WH65B weather station in FSK mode,
decoding it and publishing over Wi-Fi/MQTT with diagnostics. Measured on the bench: ~81% of packets decoded (RTL-SDR: 30-45%).

## Layout
- `sketch/` PlatformIO project. `src/profiles.h` radio profiles (add devices here), `src/decoders.h` one decoder per device,
  `src/main.cpp` radio loop + stats (core 1), `src/net.cpp` Wi-Fi/MQTT/HA discovery/OTA task (core 0; the radio never waits on the network),
  `src/pins.h` pins (FEM pins verified against Meshtastic heltec_v4 variant).
- `capture.py` serial logger. `backup/` original flash image and `ref/` local copies of upstream sources (both not in git).

## Setup and build
```
python3 -m venv venv && venv/bin/pip install platformio esptool pyserial
cd sketch
cp src/secrets.h.example src/secrets.h      # then edit: WIFI_SSID, WIFI_PASS, MQTT_PASS, OTA_PASS
../venv/bin/pio run -t upload --upload-port /dev/ttyACM0     # USB
```
Opening the USB serial port from Linux resets the board; use `capture.py` (it holds DTR/RTS low). If the board sits in ROM download mode
("waiting for download"), unplug/replug it or press RST.

## OTA (once on Wi-Fi)
```
cd sketch; OTA_PASS='<OTA_PASS from secrets.h>' ../venv/bin/pio run -e ota -t upload
```
Host `heltec-wh65b.local` (override with `-e ota --upload-port <ip>`).

## MQTT (base `heltec-wh65b/<chip-id>/`, chip-id = 12 hex chars, also in the first serial line)
- `wh65b` decoded JSON per valid packet (+rssi, label). `packet` debug JSON per packet (rssi, valid, fail reason, raw hex, profile, since_valid_ms, label).
- `stats` every 60 s: ok/bad/all (boot and window), success % (window, 10 min, since boot; expected 1 packet/16 s), rssi median/min/max, noise_floor, longest_gap_s, wifi_rssi, uptime, free_heap, profile, fw, label.
- `availability` online/offline (LWT). Home Assistant discovery under `homeassistant/sensor/heltec_wh65b_<chip-id>/...` (one device "Heltec WH65B receiver").
- Commands: `set/label` (retain it, e.g. `mosquitto_pub -r -t heltec-wh65b/<id>/set/label -m attic-29cm-plane`), `set/profile` (index or name from profiles.h, persisted),
  `set/reboot`. Label and profile are stored in NVS and survive reboot.

## Restore original firmware
`venv/bin/esptool --port /dev/ttyACM0 write-flash 0 backup/flash_16MB.bin` (add `--flash-size 16MB` if asked). Backup sha256 in `backup/SHA256`.

## Status
Early, single-user build: settings live in `secrets.h` and `profiles.h` and need a recompile. Making it configurable without
recompiling, and supporting more 868 MHz devices, is in [BACKLOG.md](BACKLOG.md).

## Credits and license
- The WH65B frame layout, CRC and checksum are ported from [rtl_433](https://github.com/merbanan/rtl_433) (`src/devices/fineoffset.c`, GPL-2.0-or-later).
- Heltec V4 front-end pin assignments follow [Meshtastic](https://github.com/meshtastic/firmware) `variants/esp32s3/heltec_v4/variant.h`.
- Radio driver: [RadioLib](https://github.com/jgromes/RadioLib).

Licensed under GPL-3.0-or-later (see [LICENSE](LICENSE)).
