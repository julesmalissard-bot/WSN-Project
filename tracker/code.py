#!/usr/bin/env python3
# tracker.py : receive the RSSI reports of the anchors (MQTT) and process them
# Part 1: receive and store the data
# Part 2: average, sector decision, exit detection, people count, alert
# Part 3: web page (http://localhost:8000), reloaded every second
# Written for Python 3.5 (Ubuntu 16.04): no f-strings

import json
import subprocess
import threading
import time
from http.server import HTTPServer, BaseHTTPRequestHandler

# ---------------- settings ----------------
TOPIC = "raspberry/cookie/rssi"   # topic used by the anchors

ANCHOR_SECTOR = {1: "Sector 1",   # anchor id -> sector name
                 2: "Sector 2"}
AVG_WINDOW = 5      # s: the sector is decided with the average of the last 5 s
EXIT_TIME = 10      # s: a tag with no data for 10 s has left
HYSTERESIS = 3      # dB: change sector only if the new one is 3 dB stronger
ALERT_COUNT = 2     # people: alert when a sector has this number or more
UPDATE_PERIOD = 1   # s: the decision is made every second
WEB_PORT = 8000     # open http://localhost:8000 in Firefox
# small triangle: the dots move to the next corner every second
# (only to show that the page is updated, not a measured position)
TRIANGLE = [(0, -6), (6, 5), (-6, 5)]

# ---------------- data ----------------
records = {}        # records[(anchor, tag)] = list of (time, rssi)
tag_sector = {}     # tag_sector[tag] = current sector name, or None (outside)
state = {}          # result of the last decision (used by the web page)
lock = threading.Lock()   # the two threads use "records": one at a time


# ======================= Part 1: receive =======================
def receive_loop():
    """Run mosquitto_sub, read each line and store it."""
    proc = subprocess.Popen(["mosquitto_sub", "-h", "localhost", "-t", TOPIC],
                            stdout=subprocess.PIPE, universal_newlines=True)
    print("Waiting for data on {} ...".format(TOPIC))

    for line in iter(proc.stdout.readline, ""):
        line = line.strip()
        print(line)

        # JSON text -> dictionary
        try:
            data = json.loads(line)
            key = (data["a"], data["t"])
            rssi = data["rssi"]
        except (ValueError, KeyError):
            continue

        # store the record with the time of arrival
        with lock:
            records.setdefault(key, []).append((time.time(), rssi))


# ======================= Part 2: decide =======================
def decide():
    """Decide the sector of each tag, count people and check the alert."""
    now = time.time()
    averages = {}    # averages[tag][anchor] = average RSSI of the last 5 s
    last_seen = {}   # last_seen[tag] = last time any anchor received the tag

    with lock:
        for (anchor, tag), recs in records.items():
            # forget records older than EXIT_TIME
            recs[:] = [(t, r) for (t, r) in recs if now - t <= EXIT_TIME]
            if not recs:
                continue
            last_seen[tag] = max(last_seen.get(tag, 0), recs[-1][0])
            recent = [r for (t, r) in recs if now - t <= AVG_WINDOW]
            if recent:
                averages.setdefault(tag, {})[anchor] = sum(recent) / len(recent)

    for tag in set(tag_sector) | set(last_seen):
        # 1) exit: no data for EXIT_TIME
        if tag not in last_seen:
            tag_sector[tag] = None
            continue
        # 2) no data in the last 5 s (but less than 10 s): keep the sector
        if tag not in averages:
            continue
        # 3) strongest anchor
        avg = averages[tag]
        best_anchor = max(avg, key=avg.get)
        best_sector = ANCHOR_SECTOR.get(best_anchor)
        current = tag_sector.get(tag)
        if current is None or current == best_sector:
            tag_sector[tag] = best_sector
            continue
        # 4) hysteresis: change only if clearly stronger
        current_anchor = [a for a, s in ANCHOR_SECTOR.items() if s == current][0]
        if current_anchor not in avg or \
                avg[best_anchor] - avg[current_anchor] >= HYSTERESIS:
            tag_sector[tag] = best_sector

    # people count and alert
    count = {}
    for sector in ANCHOR_SECTOR.values():
        count[sector] = len([t for t, s in tag_sector.items() if s == sector])
    alert = [s for s, n in count.items() if n >= ALERT_COUNT]

    return {"tags": dict(tag_sector), "averages": averages,
            "count": count, "alert": alert}


def decide_loop():
    """Decide every UPDATE_PERIOD seconds and keep the result in 'state'."""
    global state
    while True:
        state = decide()
        time.sleep(UPDATE_PERIOD)


# ======================= Part 3: web page =======================
STYLE = """
body { font-family: sans-serif; margin: 20px; background: #ffffff; color: #000000; }
h1 { font-size: 24px; margin: 0 0 4px; }
.time { color: #555; margin-bottom: 16px; }
.sectors { display: flex; gap: 16px; }
.sector { flex: 1; position: relative; height: 240px; background: #ffffff;
          border: 3px solid #000000; border-radius: 12px; }
.sector.alert { border-color: #e00000; }
.name { position: absolute; top: 10px; left: 14px; font-weight: bold; font-size: 18px; }
.count { position: absolute; bottom: 10px; left: 14px; font-size: 18px; }
.tag { position: absolute; width: 100px; text-align: center; }
.dot { width: 22px; height: 22px; border-radius: 50%; background: #000000;
       margin: 0 auto 4px; }
.rssi { font-size: 11px; color: #555; }
.outside { margin-top: 14px; }
"""


def make_page(st):
    """Build the HTML page from the last decision."""
    step = int(time.time())
    tags = st.get("tags", {})
    averages = st.get("averages", {})
    count = st.get("count", {})
    alert = st.get("alert", [])

    boxes = ""
    for sector in sorted(ANCHOR_SECTOR.values()):
        inside = sorted([t for t, s in tags.items() if s == sector])
        dots = ""
        for i, tag in enumerate(inside):
            dx, dy = TRIANGLE[(step + tag) % 3]          # fake movement
            x = 30 + i * 110 + dx
            y = 70 + dy
            avg = averages.get(tag, {})
            rssi = " / ".join("A{} {:.0f}".format(a, avg[a]) for a in sorted(avg))
            dots += ('<div class="tag" style="left:{}px; top:{}px">'
                     '<div class="dot"></div>Tag {}<div class="rssi">{}</div>'
                     '</div>').format(x, y, tag, rssi)
        n = count.get(sector, 0)
        css = "sector alert" if sector in alert else "sector"
        boxes += ('<div class="{}"><div class="name">{}</div>{}'
                  '<div class="count">{} people</div></div>').format(
                      css, sector, dots, n)

    outside = sorted([t for t, s in tags.items() if s is None])
    outside_text = ", ".join("Tag {}".format(t) for t in outside) or "none"

    return ('<!DOCTYPE html><html><head><meta charset="utf-8">'
            '<meta http-equiv="refresh" content="1">'
            '<title>WSN tracking</title><style>' + STYLE + '</style></head><body>'
            '<h1>WSN indoor tracking</h1>'
            '<div class="time">Updated ' + time.strftime("%H:%M:%S") + '</div>'
            '<div class="sectors">' + boxes + '</div>'
            '<div class="outside">Outside: ' + outside_text + '</div>'
            '</body></html>')


class PageHandler(BaseHTTPRequestHandler):
    """Answer every request from Firefox with the current page."""
    def do_GET(self):
        body = make_page(state).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, format, *args):
        pass    # do not print each request in the terminal


def web_loop():
    server = HTTPServer(("", WEB_PORT), PageHandler)
    server.serve_forever()


# ======================= main =======================
def main():
    for job in (decide_loop, web_loop):
        t = threading.Thread(target=job)
        t.daemon = True      # stops together with the main program
        t.start()
    print("Open http://localhost:{} in Firefox".format(WEB_PORT))
    receive_loop()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped.")
