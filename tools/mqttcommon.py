"""Shared helpers for the tools: MQTT credentials from sketch/src/secrets.h and the board's chip id.
The chip id comes from $CHIP_ID, or is discovered from the retained heltec-wh65b/<id>/availability topic."""
import os, re, time
import paho.mqtt.client as mqtt

HERE = os.path.dirname(os.path.abspath(__file__))
_sec = open(os.path.join(HERE, '..', 'sketch', 'src', 'secrets.h')).read()
def secret(k): return re.search(r'#define %s "?([^"\n]*)"?' % k, _sec).group(1)

def client():
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    c.username_pw_set(secret('MQTT_USER'), secret('MQTT_PASS'))
    c.connect(secret('MQTT_HOST'), int(secret('MQTT_PORT')))
    return c

def chip_id():
    if os.environ.get('CHIP_ID'): return os.environ['CHIP_ID']
    found = []
    c = client()
    c.on_message = lambda cl, u, m: found.append(m.topic.split('/')[1])
    c.subscribe('heltec-wh65b/+/availability'); c.loop_start()
    for _ in range(30):
        if found: break
        time.sleep(0.1)
    c.loop_stop(); c.disconnect()
    if not found: raise SystemExit('no board found on MQTT; set CHIP_ID')
    if len(set(found)) > 1: raise SystemExit('several boards found %s; set CHIP_ID' % sorted(set(found)))
    return found[0]
