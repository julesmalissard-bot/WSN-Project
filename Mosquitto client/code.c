#!/usr/bin/env python3
"""
rssi_to_distance.py : PC-side processing of the anchor RSSI messages.

Subscribes to  raspberry/cookie/rssi   (published by the anchors)
Filters the RSSI with a sliding median per (anchor, tag)
Estimates the distance with the log-distance path loss model
Republishes on raspberry/cookie/distance

Install:  pip install paho-mqtt
Run:      python3 rssi_to_distance.py
"""
import json
import statistics
from collections import defaultdict, deque

import paho.mqtt.client as mqtt

BROKER = "localhost"
PORT = 1883
TOPIC_IN = "raspberry/cookie/rssi"
TOPIC_OUT = "raspberry/cookie/distance"

# --- Calibration (to be measured in the lab) ---
RSSI_1M = -45.0   # average RSSI measured at 1 m (dBm)
N = 2.5           # path loss exponent (2 in free space, 2 to 3 indoors)
WINDOW = 7        # number of samples in the sliding median

samples = defaultdict(lambda: deque(maxlen=WINDOW))


def rssi_to_distance(rssi: float) -> float:
    """Log-distance model: d = 10 ** ((RSSI_1m - RSSI) / (10 * n))"""
    return 10 ** ((RSSI_1M - rssi) / (10 * N))


def on_connect(client, userdata, flags, rc, *args):
    print(f"Connected to broker (rc={rc})")
    client.subscribe(TOPIC_IN)


def on_message(client, userdata, msg):
    try:
        data = json.loads(msg.payload.decode())
        anchor, tag, rssi = data["a"], data["t"], data["rssi"]
    except (ValueError, KeyError) as err:
        print(f"Bad message {msg.payload!r}: {err}")
        return

    key = (anchor, tag)
    samples[key].append(rssi)
    filtered = statistics.median(samples[key])
    dist = rssi_to_distance(filtered)

    print(f"anchor={anchor} tag={tag} raw={rssi} dBm "
          f"median={filtered:.1f} dBm -> distance={dist:.2f} m")

    out = {"a": anchor, "t": tag, "rssi": filtered, "dist_m": round(dist, 2)}
    client.publish(TOPIC_OUT, json.dumps(out))


try:  # paho-mqtt >= 2.0
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
except AttributeError:  # paho-mqtt 1.x
    client = mqtt.Client()

client.on_connect = on_connect
client.on_message = on_message
client.connect(BROKER, PORT)
client.loop_forever()
