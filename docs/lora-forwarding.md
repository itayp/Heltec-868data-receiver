# LoRa forwarding mode (design, not implemented)

Goal: a **remote node** sits next to a sensor that is out of Wi-Fi range (garden, shed), receives the 868.345 MHz FSK packets of the WH65B (or any catalogue device),
and forwards the decoded payload over LoRa to a **home node** that has Wi-Fi and publishes to MQTT exactly like today's single board. Both nodes run the same firmware with a `role` setting
(`standalone` = today, `remote`, `home`). The existing settings store, web UI and device catalogue are reused; the remote needs no Wi-Fi or MQTT config, the home node needs no change in what it publishes.

## Radio plan
- Sensor input: FSK, 868.345 MHz as today (profile from the catalogue).
- Link: LoRa on the EU 868 MHz sub-band **g3, 869.400-869.650 MHz**, which allows 500 mW ERP and a **10 % duty cycle** (the band that allows the most for non-adaptive devices; g1 868.0-868.6 is 1 %).
  Default 869.525 MHz (centre of g3), BW 125 kHz, selectable SF7..SF10, CR 4/5, sync word 0x12 (RadioLib's private default; LoRaWAN/Meshtastic-style public networks use 0x34, so private frames are ignored by them), preamble 8, explicit header, CRC on.
  TX power 14 dBm (the Heltec V4 PA reaches ~22 dBm; stay <= 27 dBm ERP, i.e. well within 500 mW with a small antenna; start at 14 dBm).
- The SX1262 cannot receive FSK and LoRa at the same time. The remote therefore listens in FSK (WH65B packet every ~16 s, ~17 bytes at 17.24 kbps = ~8 ms on air), and only after a valid packet
  switches to LoRa, sends, and returns to FSK (`beginFSK` + profile again takes a few ms; the next WH65B packet is 16 s away so nothing is missed). Sensors that send more often need a second radio or a fast switch budget; measure it.

## Packet format (remote -> home), binary, little endian
```
off len field
0   1   magic/version   0xA1
1   1   flags           bit0 = ack requested, bit1 = rssi/snr fields present, bit2 = retransmit
2   2   node_id         16 bit, derived from chip id, configurable
4   2   seq             increments per forwarded packet (loss + dedup)
6   1   device_id       catalogue id (0 = WH65B, 1 = raw, ...)
7   1   rssi_fsk        dBm, int8: RSSI of the original FSK packet at the remote
8   1   age_s           seconds between FSK reception and this transmission (retries add up)
9   1   len             payload length N (<= 32)
10  N   payload         the raw FSK bytes after the sync word (17 bytes for WH65B), NOT decoded JSON
10+N 2  crc16           over bytes 0..9+N (LoRa's own CRC protects the frame; this guards against wrong-network collisions)
```
Forwarding the raw bytes (27 bytes total for the WH65B) keeps the airtime small and lets the home node use the same decoder, HA entities and stats as a local board; the home node adds
`rssi_fsk`, LoRa RSSI/SNR and `node_id` to the `packet` JSON. Optional AES-128-CTR of the payload with a shared key from the settings, if privacy matters (the data is only weather).

## Airtime and duty cycle
LoRa time on air, BW 125 kHz, CR 4/5, 8 preamble symbols, explicit header, CRC on, 27 byte frame:

| SF | symbol | approx. airtime | packets/h at 16 s cadence | duty cycle used |
|---|---|---|---|---|
| 7 | 1.02 ms | ~62 ms | 225 | 0.39 % |
| 8 | 2.05 ms | ~113 ms | 225 | 0.71 % |
| 9 | 4.10 ms | ~205 ms | 225 | 1.3 % |
| 10 | 8.19 ms | ~370 ms | 225 | 2.3 % |

All stay far below 10 %. Even with 3 retransmissions per packet (SF10) the use is ~9 %, so the firmware enforces a **per-hour airtime budget** (default 8 % of 3600 s = 288 s, rolling window), computed from the
RadioLib `getTimeOnAir()` value of each frame; when the budget is exhausted frames are dropped and counted (`lora_dropped`). Forwarding every second sensor packet or averaging is a configuration option
for slow links. Always check the current ETSI EN 300 220 / national rules (10 % and 500 mW ERP for g3 are the values assumed here) and use a proper 868 MHz antenna.

## Ack / retransmit
- Default **no ack** (fire and forget): weather data is repetitive, the next packet follows in 16 s and the home node counts gaps via `seq`.
- Optional **ack mode**: flag bit0; the home node answers within ~100 ms with a 6 byte ack (magic 0xA2, node_id, seq, crc). The remote opens a short LoRa RX window right after TX, retries up to 2 times with random backoff 0.2-1 s,
  and gives up (counts `lora_noack`). Acks cost home-node airtime too (same budget); with SF7-SF9 this is still < 2 % total.
- Home-side dedup by (node_id, seq); `age_s` lets the home node timestamp the observation.

## Home node behaviour
Stays in LoRa RX continuously (it may also keep its own FSK reception only if a second radio exists; a single board cannot do both, so `home` mode is LoRa-only), verifies the CRC and node allow-list, decodes the payload with the device from the catalogue,
and publishes the same topics as a standalone board (`wh65b`, `packet`, `stats`) plus per-remote entities: link RSSI/SNR, success % computed from `seq`, remote uptime/battery. HA discovery gets one device per remote node.

## Remote node additions
Role setting and node id in the web UI; OLED page showing FSK receive stats plus LoRa TX count, airtime budget used, last ack; no Wi-Fi needed (the radio loop already does not depend on the network). A remote can run from a small solar panel / battery
(deep sleep between expected packets is possible since the WH65B cadence is known, but needs the sync logic of the Reception page).

## Tests with a second board
1. Bench: two boards 1 m apart, `remote` sends a fixed test frame every 10 s; verify frame CRC, seq, and measured vs. `getTimeOnAir()` airtime (logic analyser or the home RX timestamp diff).
2. FSK/LoRa switching: feed the remote with the real WH65B (or a second board transmitting FSK frames) and check that no WH65B packets are lost during the switch (compare ok% with a standalone board next to it for an hour).
3. Range: walk test per SF (7, 9, 10) with RSSI/SNR logging on the home node; find the SF with >= 95 % delivery at the real distance and with the antennas in place.
4. Duty cycle: force 1 packet/s and confirm the budget limiter stops TX at the configured fraction and recovers; check there is no TX when the budget is exhausted.
5. Ack mode: unplug the home node, check retries/backoff/noack counters and that the remote's FSK receiving keeps working; then reconnect and verify dedup.
6. Interference: run next to an LoRaWAN/Meshtastic node on 869.525 and check coexistence; consider channel selection (869.4-869.65).
7. Long run: 24 h side by side with a standalone board; compare packet counts and the end-to-end latency (`age_s` + LoRa time).
