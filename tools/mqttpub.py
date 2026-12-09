#!/usr/bin/env python3
"""usage: mqttpub.py <subtopic> <payload>   e.g. mqttpub.py set/label attic-29cm
Publishes to subgig/<chip-id>/<subtopic>; credentials from sketch/src/secrets.h (never printed)."""
import sys
from mqttcommon import client, chip_id
c = client(); c.loop_start()
c.publish('subgig/%s/%s' % (chip_id(), sys.argv[1]), sys.argv[2]).wait_for_publish(); c.loop_stop()
