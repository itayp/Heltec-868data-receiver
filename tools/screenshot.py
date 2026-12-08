#!/usr/bin/env python3
"""Grab the OLED framebuffer over MQTT and write PNGs (4x, OLED-blue on black).
usage: screenshot.py [outdir] [pages, default 1-6; 0 = whatever is shown now]   e.g.  screenshot.py /tmp/shots 1 2 4
Credentials are read from sketch/src/secrets.h (never printed). Needs: pip install paho-mqtt"""
import base64, os, re, sys, threading, time, zlib, struct
import paho.mqtt.client as mqtt

HERE = os.path.dirname(os.path.abspath(__file__))
sec = open(os.path.join(HERE, '..', 'sketch', 'src', 'secrets.h')).read()
g = lambda k: re.search(r'#define %s "?([^"\n]*)"?' % k, sec).group(1)
sys.path.insert(0, HERE)
from mqttcommon import chip_id
CHIP = chip_id()
BASE = 'heltec-wh65b/%s/' % CHIP
SCALE = 4; FG = (60, 220, 255); BG = (0, 0, 0)

def png(path, fb):
    w, h = 128 * SCALE, 64 * SCALE; rows = []
    for y in range(64):
        line = bytearray()
        for x in range(128):
            on = (fb[(y >> 3) * 128 + x] >> (y & 7)) & 1
            line += bytes(FG if on else BG) * SCALE
        rows += [b'\x00' + bytes(line)] * SCALE
    def chunk(t, d): c = struct.pack('>I', len(d)) + t + d; return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))

out = sys.argv[1] if len(sys.argv) > 1 else '.'
pages = [int(a) for a in sys.argv[2:]] or [1, 2, 3, 4, 5, 6]
got = {}; ev = threading.Event()
c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2); c.username_pw_set(g('MQTT_USER'), g('MQTT_PASS'))
def on_msg(cl, u, m): got['fb'] = base64.b64decode(m.payload); ev.set()
c.on_message = on_msg; c.connect(g('MQTT_HOST'), int(g('MQTT_PORT'))); c.subscribe(BASE + 'screenshot'); c.loop_start(); time.sleep(0.5)
os.makedirs(out, exist_ok=True)
for p in pages:
    ev.clear(); (c.publish(BASE + 'set/display', str(p)) if p else None); time.sleep(1.2); c.publish(BASE + 'set/screenshot', '1')
    if ev.wait(5) and len(got['fb']) == 1024: png(os.path.join(out, ('page%d.png' % p) if p else 'current.png'), got['fb']); print('wrote', ('page%d.png' % p) if p else 'current.png')
    else: print('page %d: no screenshot received' % p)
c.loop_stop()
