# SubGig Sniffer

Heltec WiFi LoRa 32 V4 (ESP32-S3 + SX1262) receiving a Fine Offset WH65B weather station in FSK mode,
decoding it and publishing over Wi-Fi/MQTT with diagnostics. Measured on the bench: ~81% of packets decoded (RTL-SDR: 30-45%).

## Layout
- `sketch/` PlatformIO project. `src/devices.h` device catalogue (decoder + HA entities + OLED weather hook), `src/profiles.h` radio profiles (each points at a device),
  `src/decoders.h` decoder functions, `src/settings.*` NVS settings, `src/web.*` settings web UI / captive portal,
  `src/main.cpp` radio loop + stats (core 1), `src/net.cpp` Wi-Fi/setup AP/MQTT/HA discovery/OTA task (core 0; the radio never waits on the network),
  `src/pins.h` pins (FEM pins verified against Meshtastic heltec_v4 variant).
- `tools/screenshot.py` OLED framebuffer over MQTT -> PNG. `tools/mqttpub.py` tiny publisher (board found automatically, or set `CHIP_ID`). `tools/shot.sh` webcam grab. `capture.py` serial logger. `backup/` original flash image and `ref/` local copies of upstream sources (both not in git).

## Setup (new user, fw 0.6+): no recompiling needed
1. Build and flash once over USB (needs no `secrets.h`):
   ```
   python3 -m venv venv && venv/bin/pip install platformio esptool pyserial
   cd sketch && ../venv/bin/pio run -t upload --upload-port /dev/ttyACM0
   ```
2. A fresh board has no Wi-Fi settings, so it opens its own access point **`SubGig-Setup-XXXX`** (open network; the name and `http://192.168.4.1` are also shown on the OLED).
   Join it with a phone or laptop. The captive portal opens by itself; if not, browse to `http://192.168.4.1`.
3. Fill the form: Wi-Fi name + password, MQTT broker/user/password, optional topic prefix (default `subgig`), Home Assistant discovery prefix (default `homeassistant`),
   device name, hostname, and an **admin password** (required on a fresh device, min 6 characters). Save: the board reboots and joins your Wi-Fi.
4. Later changes: `http://<ip>/` or `http://<hostname>.local/` (user `admin`, the admin password). Pages: status (live), settings (everything above + label, radio profile,
   screen timeout), reboot, factory reset. Leave a password field blank to keep the old one. Wi-Fi/MQTT/name changes reboot the board; label, profile and screen timeout apply at once.
   `/status.json` returns the same status as JSON.

When does the setup AP open? (a) no Wi-Fi settings or no admin password yet; (b) Wi-Fi has been down for 3 minutes (setting "Open setup AP after N seconds", min 30 s) -
the AP runs next to the Wi-Fi retries and closes by itself once the network is back, so a router reboot never strands the board;
(c) on request: hold the PRG button for 5 s within about 8 s after boot (press it *after* releasing RESET; holding PRG while resetting enters the ROM download mode),
or MQTT `set/setup` payload `portal`, which keeps the AP open for 15 minutes. If an admin password exists the portal asks for it too (user `admin`).
The radio keeps receiving and publishing the whole time. Factory reset (web UI) wipes all settings and the next boot is a fresh setup.
**Updating from fw 0.5 or building with `secrets.h`:** if `src/secrets.h` exists (copy `secrets.h.example`), its values are used once as defaults to seed an *empty* settings store
(the old `OTA_PASS` becomes the admin password), so an already deployed board keeps working after the OTA update with no action. After a factory reset `secrets.h` is not re-applied.
Settings live in NVS namespace `cfg`; label/profile/screen settings in `wh65b` and `ui` (unchanged).

## Build / USB flash
```
cd sketch
../venv/bin/pio run -t upload --upload-port /dev/ttyACM0     # USB
```
Opening the USB serial port from Linux resets the board; use `capture.py` (it holds DTR/RTS low). If the board sits in ROM download mode
("waiting for download"), unplug/replug it or press RST.

## OTA (once on Wi-Fi)
```
cd sketch; OTA_PASS='<admin password>' ../venv/bin/pio run -e ota -t upload
```
The OTA password is the admin password. Host `subgig-sniffer.local` (use `-e ota --upload-port <ip>` if you changed the hostname).

## MQTT (base `<prefix>/<chip-id>/`, default prefix `subgig`, chip-id = 12 hex chars, also in the first serial line)
- `wh65b` (the selected device's topic, e.g. `raw` for the raw profile) decoded JSON per valid packet (+rssi, label). `packet` debug JSON per packet (rssi, valid, fail reason, raw hex, profile, since_valid_ms, label).
- `stats` every 60 s: ok/bad/all (boot and window), success % (window, 10 min, since boot; expected 1 packet/16 s), rssi median/min/max, noise_floor, longest_gap_s, wifi_rssi, uptime, free_heap, profile, fw, label.
- `availability` online/offline (LWT). Home Assistant discovery under `<discovery prefix>/sensor/subgig_<chip-id>/...` (one device, default name "SubGig Sniffer"). The decoded-data sensors follow the selected profile's device: switching to `raw` removes the WH65B entities from HA, switching back restores them.
- Commands: `set/label` (retain it, e.g. `mosquitto_pub -r -t subgig/<id>/set/label -m attic-29cm-plane`), `set/profile` (index or name from profiles.h, persisted),
  `set/reboot`, `set/setup` (payload `portal`: open the setup AP for 15 min). Label and profile are stored in NVS and survive reboot.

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

## Adding a device
The catalogue is `src/devices.h` (what a device is) plus `src/profiles.h` (how to receive it). Steps:
1. **Decoder** in `src/decoders.h`: `static int decode_xyz(const uint8_t* b, int len, char* json, size_t n)`. Return `DEC_OK` (0) or a fail code (`DEC_SHORT`, `DEC_BAD_FAMILY`, `DEC_BAD_CRC`);
   on success write JSON *fields without braces* (`"temperature_C":1.5,"humidity":50`) into `json`. Reuse `crc8()` for checksums.
2. **HA entities**: a `static const HaEnt XYZ_ENTS[]` in `src/devices.h`, one row per sensor: `{key, name, json field, unit, device_class, state_class}`.
   Keys must be unique per device (they form the HA unique id `subgig_<chip>_<key>`).
3. **Device entry**: `static const Device DEV_XYZ = {"XYZ", "xyz", decode_xyz, wx_fn_or_nullptr, XYZ_ENTS, count};` - `"xyz"` is the MQTT sub-topic of the decoded JSON.
   If the device is a weather station, write `bool xyz_wx(const uint8_t*, Wx&)` to fill the OLED weather page (temp, humidity, wind, rain, UV, lux, battery); use `nullptr` otherwise (the page then says "raw sniffer / no weather").
   Add `&DEV_XYZ` to `DEVICES[]` so its stale HA entities are removed when another profile is selected.
4. **Profile** at the *end* of `PROFILES[]` in `src/profiles.h`: name, frequency MHz, bitrate kbps, deviation kHz, RX bandwidth kHz, sync word bytes + length, preamble bits, fixed packet length in bytes (after the sync word), `&DEV_XYZ`.
   Find these with the `raw` profile (logs hex of everything after the 2D D4 sync word) or `rtl_433 -A`/`-X`. Mind the EU 868 MHz band plan.
5. Build, flash, select the profile in the web UI or with `mosquitto_pub -t <prefix>/<id>/set/profile -m xyz`. The `packet` topic shows RSSI, validity and raw hex for every packet, which is the way to debug a new decoder.
Only one profile is active at a time and packets must be fixed-length FSK with a sync word; variable-length or OOK devices need more work in `main.cpp`.

## Status
Fw 0.6.0: configurable without recompiling (setup AP + web UI) and a device catalogue with WH65B and a raw sniffer. Open items are in [BACKLOG.md](BACKLOG.md);
the LoRa forwarding design is in [docs/lora-forwarding.md](docs/lora-forwarding.md).

## Credits and license
- The WH65B frame layout, CRC and checksum are ported from [rtl_433](https://github.com/merbanan/rtl_433) (`src/devices/fineoffset.c`, GPL-2.0-or-later).
- Heltec V4 front-end pin assignments follow [Meshtastic](https://github.com/meshtastic/firmware) `variants/esp32s3/heltec_v4/variant.h`.
- Radio driver: [RadioLib](https://github.com/jgromes/RadioLib).

Licensed under GPL-3.0-or-later (see [LICENSE](LICENSE)).
