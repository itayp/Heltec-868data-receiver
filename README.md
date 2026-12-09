# SubGig Sniffer

Heltec WiFi LoRa 32 V4 (ESP32-S3 + SX1262) receiving a Fine Offset WH65B weather station in FSK mode,
decoding it and publishing over Wi-Fi/MQTT with diagnostics. Measured on the bench: ~81% of packets decoded (RTL-SDR: 30-45%).

## Layout
- `sketch/` PlatformIO project. `src/profiles.h` radio profiles (add devices here), `src/decoders.h` one decoder per device,
  `src/main.cpp` radio loop + stats (core 1), `src/net.cpp` Wi-Fi/MQTT/HA discovery/OTA task (core 0; the radio never waits on the network),
  `src/pins.h` pins (FEM pins verified against Meshtastic heltec_v4 variant).
- `tools/screenshot.py` OLED framebuffer over MQTT -> PNG. `tools/mqttpub.py` tiny publisher (board found automatically, or set `CHIP_ID`). `tools/shot.sh` webcam grab. `capture.py` serial logger. `backup/` original flash image and `ref/` local copies of upstream sources (both not in git).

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
Host `subgig-sniffer.local` (override with `-e ota --upload-port <ip>`).

## MQTT (base `subgig/<chip-id>/`, chip-id = 12 hex chars, also in the first serial line)
- `wh65b` decoded JSON per valid packet (+rssi, label). `packet` debug JSON per packet (rssi, valid, fail reason, raw hex, profile, since_valid_ms, label).
- `stats` every 60 s: ok/bad/all (boot and window), success % (window, 10 min, since boot; expected 1 packet/16 s), rssi median/min/max, noise_floor, longest_gap_s, wifi_rssi, uptime, free_heap, profile, fw, label.
- `availability` online/offline (LWT). Home Assistant discovery under `homeassistant/sensor/subgig_<chip-id>/...` (one device "SubGig Sniffer").
- Commands: `set/label` (retain it, e.g. `mosquitto_pub -r -t subgig/<id>/set/label -m attic-29cm-plane`), `set/profile` (index or name from profiles.h, persisted),
  `set/reboot`. Label and profile are stored in NVS and survive reboot.

## OLED + button UI
Built-in 128x64 SSD1306 (Vext GPIO36 active-low, SDA 17, SCL 18, RST 21) and the PRG button (GPIO0). White LED GPIO35 blinks 120 ms on every valid packet.
Short press = next page, long press (0.8 s) = page action. Screen is blanked after 2 min without a press (first press only wakes it).
The UI runs in its own low-priority task on core 0 and reads a snapshot of shared state; the radio loop never waits for it.
1. **Weather** (default): big temperature, humidity, wind compass with arrow, avg/gust, rain counter, UV/lux, "last packet N s ago", moon/cloud/sun from lux, rain drops if the rain counter rose in the last hour.
2. **Reception** (antenna test): success % over the last 40 expected 16 s slots, last packet RSSI bar with noise-floor marker, margin, hit/miss timeline, "next in N s", longest gap.
3. **Channel**: 32 s scrolling graph of instantaneous RSSI (50 ms samples, 250 ms peaks) with ticks for valid packets.
4. **Site survey**: long press starts a 10 min timed test (long press again cancels). Live countdown/score, then a score card with 1-5 stars (>=90% 5, >=75 4, >=55 3, >=30 2, else 1). The last 5 results (label, %, stars) are kept in NVS and listed on this page. Label = current label, so set the label first.
5. **Packets**: last 4 packets (age, RSSI, OK/CRC/FAM/SHT, first bytes).
6. **System**: Wi-Fi RSSI + IP, MQTT state, uptime, fw, label, profile, LED, chip id. Long press toggles "screen always on".

Extra MQTT commands (`subgig/<id>/...`): `set/led` on|off (persisted), `set/display` on|off|1..6|c<0-255 contrast>|timeout <s>|dump|screenshot, `set/screenshot`,
`set/survey` `<minutes> [label]` or `stop`. Survey results are published (not retained) to `survey`.
Screenshots: `venv/bin/python tools/screenshot.py outdir [pages]` (page 0 = current screen) pulls the exact framebuffer (base64 on topic `screenshot`) and writes 4x PNGs.
Boot also prints every page rendered with demo data as ASCII art on serial (`# ---- screen pageN ----`).

## Home Assistant control (fw 0.5.0)
MQTT discovery adds these entities to the "SubGig Sniffer" device (state topics are retained and also follow changes made with the button):
| Entity | Type | Command topic (`subgig/<id>/`) | Notes |
|---|---|---|---|
| Screen | switch | `set/screen` on/off | state `state/screen` (also reflects timeout and button wake) |
| Screen timeout | number 0-3600 s, step 10, box | `set/timeout` | 0 = always on; persisted; default 120. Same as `set/display timeout <s>` |
| Screen page | select (Weather, Reception, Channel, Survey, Packets, System) | `set/page` | selecting a page wakes the screen |
| Contrast | number 0-255 | `set/contrast` | persisted |
| Packet LED | switch | `set/led` on/off | persisted, `state/radio` |
| Start survey | button | `set/survey` payload `start` | runs the persisted number of minutes with the current label; pressing while running cancels |
| Survey minutes | number 1-60 | `set/survey_minutes` | persisted (default 10), also used by the button long press |
| Last survey success | sensor % | state `survey/last` (retained) | attributes: label, minutes, ok, expected, stars, rssi_median, noise_floor, margin_db, longest_gap_s, profile, fw, finished_uptime_s |
| Survey state | sensor idle/running | state `state/radio` | attribute `remaining_s` |
The long-press "always on" toggle on the System page sets the timeout to 0 and restores the previous value when toggled back.
Each survey is also published (not retained) to `survey`.

Example automation: screen on with presence, off 5 minutes after it clears (entity ids depend on your HA naming; adjust `binary_sensor.office_presence` and the `switch.subgig_sniffer_screen`):
```yaml
alias: SubGig screen follows presence
mode: restart
trigger:
  - platform: state
    entity_id: binary_sensor.office_presence
    to: "on"
    id: present
  - platform: state
    entity_id: binary_sensor.office_presence
    to: "off"
    for: "00:05:00"
    id: gone
action:
  - choose:
      - conditions: [{condition: trigger, id: present}]
        sequence:
          - service: number.set_value
            target: {entity_id: number.subgig_sniffer_screen_timeout}
            data: {value: 0}        # stay on while someone is there
          - service: switch.turn_on
            target: {entity_id: switch.subgig_sniffer_screen}
      - conditions: [{condition: trigger, id: gone}]
        sequence:
          - service: switch.turn_off
            target: {entity_id: switch.subgig_sniffer_screen}
          - service: number.set_value
            target: {entity_id: number.subgig_sniffer_screen_timeout}
            data: {value: 120}      # back to the normal auto-off
```

## Credits
Pin map and front-end details checked against the Meshtastic firmware `heltec_v4` variant (GPL-3.0); display via U8g2 (BSD-2-Clause); radio via RadioLib (MIT);
WH65B frame layout from rtl_433 `fineoffset.c` (GPL-2.0-or-later). No code was copied from ropg/heltec_esp32_lora_v3 or Meshtastic's screen UI; the UI is original.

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
