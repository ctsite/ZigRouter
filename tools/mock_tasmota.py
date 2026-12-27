#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Answer like a Tasmota Zigbee coordinator, to try the device names on a router.

  python3 tools/mock_tasmota.py [--port 80] [--bind 0.0.0.0] [--devices 24]

Only /cm with ZbStatus1 and ZbStatus2 <number or address>, as Tasmota's source
answers them; every name is made up. A list over 4000 characters is cut to its
first 130, as Tasmota's log does (try --devices 90). A command without a matching Referer gets
no answer at all, as from Tasmota. --password locks it, --no-zigbee is a
Tasmota without Zigbee, --silent never answers, --html is some other web
server, --break N stops answering from device N on, --delay slows it down.
"""
import argparse
import base64
import json
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

NAMES = ["客廳主燈", "廚房感應器", 'Desk "left" lamp', "玄關\\開關", "Hallway <b>&amp;", "", "ベランダの温度計", "Garage door"]
MODELS = ["TRADFRI bulb E27 WS opal 980lm", "lumi.motion.ac02", "SNZB-02", "", "RWL021"]


def cut(name):  # at 32 bytes, wherever that falls
    return name.encode()[:32]


def address(i):
    return 0x1000 + i * 257


def device(i, full):
    name = NAMES[i % len(NAMES)]
    if name and i >= len(NAMES):
        name += " %d" % (i + 1)
    if i == 9:
        name = "二樓走廊盡頭的窗簾馬達控制器"
    d = b'{"Device":"0x%04X"' % address(i)
    if name:
        d += b',"Name":' + json.dumps("@").encode().replace(b"@", cut(name).replace(b"\\", b"\\\\").replace(b'"', b'\\"'))
    if not full:
        return d + b"}"
    d += b',"IEEEAddr":"0x%016X"' % (0x00158D0000000000 + i)
    if MODELS[i % len(MODELS)]:
        d += b',"ModelId":' + json.dumps(MODELS[i % len(MODELS)]).encode() + b',"Manufacturer":"Made up"'
    return d + b',"Endpoints":[1,2,3],"Config":["O01","L01.2","T01"],"HueEmulation":false}'


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, kind="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Cache-Control", "no-cache, no-store, must-revalidate")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        a, url = ARGS, urlparse(self.path)
        command = parse_qs(url.query).get("cmnd", [""])[0]
        print(self.client_address[0], command, flush=True)
        time.sleep(a.delay)
        if a.silent:
            time.sleep(30)
            return
        if a.html or url.path != "/cm":
            return self.reply(200 if a.html else 404, b"<html>hello</html>", "text/html")
        if not self.headers.get("Referer", "").startswith("http://%s/" % self.headers.get("Host")):
            return
        if a.password and self.headers.get("Authorization") != "Basic " + base64.b64encode(("admin:" + a.password).encode()).decode():
            return self.reply(401, b'{"WARNING":"Need user=<username>&password=<password>"}')
        word, _, arg = command.partition(" ")
        if a.no_zigbee:
            return self.reply(200, b'{"Command":"Unknown","Input":"%s"}' % word.upper().encode())
        if word == "ZbStatus1":
            line = b'{"ZbStatus1":[' + b",".join(device(i, False) for i in range(a.devices)) + b"]}"
            if len(line) > 4000 - 60:
                line = line[:90] + b"... %d truncated" % len(line)
            # What the web server makes of a log line: up to its last brace, then one more.
            return self.reply(200, line[:line.rfind(b"}")] + b"}" if b"}" in line else b"{}")
        if word == "ZbStatus2":
            n = [address(i) for i in range(a.devices)].index(int(arg, 16)) if arg.startswith("0x") and int(arg, 16) in map(address, range(a.devices)) \
                else int(arg) - 1 if arg.isdigit() and 1 <= int(arg) <= min(a.devices, 99) else -1
            if a.break_at and n + 1 >= a.break_at:
                return
            if n >= 0:
                return self.reply(200, b'{"ZbStatus2":[' + device(n, True) + b"]}")
        self.reply(200, b'{"ZbStatus":"Unknown device"}')


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--port", type=int, default=80)
    p.add_argument("--bind", default="0.0.0.0")
    p.add_argument("--devices", type=int, default=24)
    p.add_argument("--password", default="")
    p.add_argument("--delay", type=float, default=.03)
    p.add_argument("--break", dest="break_at", type=int, default=0)
    for flag in ("--no-zigbee", "--silent", "--html"):
        p.add_argument(flag, action="store_true")
    ARGS = p.parse_args()
    ThreadingHTTPServer((ARGS.bind, ARGS.port), Handler).serve_forever()
