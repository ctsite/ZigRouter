#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Serve the web page against a fake ZigRouter, for work on the page.

  python3 tools/mock_server.py [--port 8099] [--state online] [--nodes 24]

The page is rebuilt on every load. The fake device pairs, leaves, reports,
restarts its Zigbee module and draws a made-up mesh. --state starts it
elsewhere: no_network, choosing, no_answer or online. --fail makes joins,
reports and module restarts fail, --closed leaves every network closed.
Names come from any address but those ending in .1 (nobody there), .2 (locked,
password "secret"), .3 (no Tasmota), .4 (no Zigbee) and .5 (another network's).
--update offers a newer version; with --fail its download breaks off, and
--fail alone makes the check for updates fail, --limited has the server refuse
it. --auto SECONDS has it check by itself that long after the start. --beta
starts it on the Beta channel, where it finds 0.4.0-beta.1. --hotspot starts it
unset, behind its hotspot: "Home" takes any password but "wrongpass", and
joining the other networks fails, each in its own way. --own runs a version
somebody built, which is offered the official one. A file for it is judged as
the device would, by the signature tools/sign.py makes, unless --fail refuses
all of them. --silent is a coordinator that confirms nothing, --alone a router
that hears no device of its network, --client a computer on the serial bridge.
--old is a module that still has the network it ran as a coordinator.
--link ready is one with a Wi-Fi path to a bridge (docs/wifi-link.md), --link used
one that carries messages now, and --link lost one whose bridge is silent.
That bridge is --at HOST:PORT, where another one of these answers as --bridge NAME.
"""
import argparse
import json
import random
import subprocess
import sys
import tempfile
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from sign import verdict  # noqa: E402

OUT = Path(tempfile.mkdtemp(prefix="zigrouter-mock-"))


class Device:
    def __init__(self, a):
        self.a, self.t0 = a, time.time()
        self.state, self.error, self.until, self.then = ("no_network", "was_coordinator", 0, None) if a.old else (a.state, "", 0, None)
        self.interval, self.lang, self.bridge = 300, "", False
        self.hostname, self.signed_only, self.own, self.channel = "", True, a.own, "beta" if a.beta else "stable"
        self.ping_id, self.ping_at = 0, 0
        self.relay_on = True
        self.ok, self.failed, self.last = 3, 0, time.time() - 130
        self.map_at = self.search_at = self.scan_at = self.gone = 0
        self.wifi = {"connected": not a.hotspot, "ssid": "" if a.hotspot else "Home", "error": "", "via": "hotspot" if a.hotspot else "home"}
        self.version, self.up, self.up_at, self.up_err, self.offer, self.checked = "0.2.0", "idle", 0, "", False, 0
        self.by_hand, self.auto = True, time.time() + a.auto if a.auto else 0
        self.mesh(a.nodes)
        self.names = {"rev": 0, "host": ""}
        self.kept, self.asking = [], None

    def device(self, i, full):
        given = ["客廳主燈", "廚房感應器", "Desk \"left\" lamp", "", "玄關開關", "Hallway <b>&amp;", "ベランダの温度計", "Garage door", "二樓走廊盡頭的窗簾馬達控制器"]
        name = given[i % 9] + (" %d" % (i // 9 + 1) if i > 8 and given[i % 9] else "")
        return [self.nodes[i + 2][0], name, ["TRADFRI bulb E27 WS opal 980lm", "SNZB-02", "RWL021"][i % 3] if full else ""]

    def read_names(self):
        a, t = self.asking, time.time()
        if not a or t < a["until"]:
            return
        self.asking, n, end = None, self.names, a["host"].rsplit(".")[-1]
        why = {"1": "no_connection", "3": "not_tasmota", "4": "not_zigbee"}.get(end, "password" if end == "2" and a["password"] != "secret" else "")
        n.pop("error", None), n.pop("node", None)
        if why:
            n.update(error=why, tried=a["host"], **({"node": a["node"]} if a["node"] else {}))
            return
        all_of = range(len(self.nodes) - 2)
        if a["node"]:
            i = next((i for i in all_of if self.nodes[i + 2][0] == a["node"]), None)
            self.kept = [d for d in self.kept if d[0] != a["node"]] + [self.device(i, True)]
        else:
            self.kept, self.password, n["at"] = [self.device(i, False) for i in all_of], a["password"], t
            n.update(host=a["host"], locked=bool(a["password"]), other=end == "5")
        n.update(rev=n["rev"] + 1, count=len(self.kept), named=sum(1 for d in self.kept if d[1]))

    def names_status(self):
        self.read_names()
        n = {k: v for k, v in self.names.items() if k != "at"}
        if n["host"]:
            n["age"] = int(time.time() - self.names["at"])
        n["state"] = "reading" if self.asking else "idle"
        if self.asking and len(self.nodes) > 70 and not self.asking["node"]:
            n["done"] = int((6 - self.asking["until"] + time.time()) / 6 * len(self.nodes))
        return n

    def go(self, state, seconds, then):
        self.state, self.until, self.then = state, time.time() + seconds, then

    def tick(self):
        while self.then and time.time() >= self.until:
            then, self.then = self.then, None
            then()

    def end(self, state, error=""):
        self.state, self.error = state, error

    def mesh(self, count):
        r = random.Random(7)
        eui = lambda: "%016x" % r.getrandbits(64)
        self.nodes = [[0x3A7C, 1, 2, eui()], [0, 0, 2, eui()]]
        at = [(0, 0, 0), (2.2, .4, .5)]
        while len(self.nodes) < count:
            self.nodes.append([r.randrange(1, 0xFFF0), 2 if r.random() < .45 else 1, 2, eui()])
            at.append(tuple(r.uniform(-3, 3) for _ in range(3)))
        self.links = []
        self.links += [[1, 0, 204], [0, 1, 187]]
        for i in range(len(at)):
            near = sorted((sum((p - q) ** 2 for p, q in zip(at[i], at[j])) ** .5, j) for j in range(len(at)) if j != i and {i, j} != {0, 1})
            for d, j in near[:1 if self.nodes[i][1] == 2 else 4]:
                q = max(8, min(255, int(300 - d * 75 + r.uniform(-25, 25))))
                self.links.append([j, i, q if self.nodes[i][1] != 2 or r.random() < .7 else 0])
                if self.nodes[i][1] != 2 and self.nodes[j][1] != 2:
                    self.links.append([i, j, max(8, min(255, q + r.randrange(-30, 30)))])
        for n in self.nodes[-2:]:
            n[2] = 3 if n[1] == 1 else n[2]

    def map(self):
        if not self.map_at:
            return {"state": "idle", "age": 0, "nodes": [], "links": []}
        age = time.time() - self.map_at
        shown = min(len(self.nodes), 4 + int(age * 3))
        run = shown < len(self.nodes)
        nodes = [[n[0], n[1], 1 if run and i > shown / 2 and n[1] < 2 else n[2], n[3]] for i, n in enumerate(self.nodes[:shown])]
        return {"state": "running" if run else "done", "age": 0 if run else int(age - len(self.nodes) / 3), "nodes": nodes,
                "links": [l for l in self.links if l[0] < shown and l[1] < shown]}

    NETS = [("Home", -48, True), ("Home", -71, True), ("Café <b>&amp; Garden, 2nd floor corner", -63, True), ("No address", -70, True), ("Out of reach", -84, True), ("Guest", -58, False)]

    def join_wifi(self, ssid, password):
        self.wifi.update(connected=False, ssid=ssid, error="", at=time.time())
        self.wifi["end"] = {"No address": "no_ip", "Out of reach": "not_found"}.get(ssid, "wrong_password" if password == "wrongpass" else "failed" if ssid.startswith("Caf") else "")

    def wifi_status(self):
        w = self.wifi
        if "end" in w and time.time() - w["at"] > 4:
            w["error"] = w.pop("end")
            w["connected"] = not w["error"]
        ok = w["connected"]
        return {"connected": ok, "ssid": w["ssid"], "rssi": -57 if ok else 0, "channel": 6, "ip": "127.0.0.1" if ok else "", "gateway": "", "mac": "02:00:00:00:00:01",
                "hostname": self.hostname or "zigrouter-7c2e", "hotspot": w["via"] == "hotspot", "hotspot_ssid": self.hostname or "ZigRouter-7C2E", "error": w["error"], "via": w["via"]}

    def update(self):
        t, newest = time.time() - self.up_at, "0.4.0-beta.1" if self.channel == "beta" else "0.3.0"
        if self.auto and self.up == "idle" and time.time() > self.auto:
            self.up, self.up_at, self.by_hand, self.auto, t = "checking", time.time(), False, 0, 0
        if self.up == "checking" and t > 1.5:
            self.up, self.offer, self.checked = "idle", self.own or self.a.update and self.version == "0.2.0" or self.channel == "beta" and "beta" not in self.version, time.time()
            if self.a.fail and not self.a.update:
                self.up_err, self.checked = "no_connection" if self.by_hand else "", 0
            elif self.a.limited:
                self.up_err, self.offer, self.checked = "too_many", False, 0
        if self.up == "downloading" and self.a.fail and t > 3:
            self.up, self.up_err = "idle", "interrupted"
        if self.up == "downloading" and t > 6:
            self.up = "restarting"
        if self.up == "restarting" and t > 12:
            self.up, self.version, self.offer, self.own, self.t0 = "idle", newest, False, False, time.time()
        u = {"state": self.up, "error": self.up_err, "host": "api.github.com", "channel": self.channel}
        if self.checked:
            u["checked_ago"] = int(time.time() - self.checked)
        if self.offer:
            u.update(version=newest, size=415000, **({"back": True} if self.own else {}), notes={"en": ["Made-up note one", "Made-up note two, long enough to wrap onto a second line on a phone"],
                                                          "zh-Hant": ["模擬的更新說明一", "模擬的更新說明二，長到在手機上會換成兩行，用來看排版是否正常"]})
            if self.up == "downloading":
                u["done"] = int(min(1, t / 6) * 415000)
        return u

    def status(self):
        if self.update()["state"] != "idle":
            return {"update": {"version": "", "done": 0, **{k: v for k, v in self.update().items() if k in ("state", "version", "size", "done")}}}
        z = {"state": self.state, "error": self.error, "stack": "" if self.state in ("no_answer", "starting", "off") else "9.1.2.0",
             "ezsp": 19, "eui64": self.nodes[0][3],
             "search_left": max(0, -int((time.time() - self.search_at - 30) // 1)) if self.state == "scanning" else 30}
        if self.state == "choosing":
            z["networks"] = [{"channel": 15, "pan": 0x1A62, "lqi": 212}, {"channel": 20, "pan": 0x8F01, "lqi": 88}]
        if self.state == "online":
            z.update(node=0x3A7C, pan=0x1A62, channel=15, power=20, neighbors=9, children=3,
                     next_hop={"node": 0, "lqi": 204, "rssi": -58},
                     reports={"ok": self.ok, "failed": self.failed, "last_ago": int(time.time() - self.last)})
            if self.a.silent:
                z["reports"].update(failed=14, last_ago=4210)
            if self.a.alone:
                z.update(neighbors=0, children=0, reports={"ok": 0, "failed": 2})
                del z["next_hop"]
            if self.ping_id:
                t, each = time.time() - self.ping_at, 3 if self.a.fail else .55
                n = min(4, int(t / each) + 1)
                z["ping"] = {"id": self.ping_id, "running": t < 4 * each, "node": 0, "sent": n, "of": 4, "ok": 0}
                if not self.a.fail:
                    z["ping"].update(ok=n, min=18, avg=27, max=41, lqi=204, rssi=-58)
        return {"id": "7C2E", "version": self.version, "build": "mock-" + self.version, "official": not self.own, "signed_only": self.signed_only, "core": "3.1.2", "sdk": "2.2.2", "chip": "ESP8266EX",
                "cpu_mhz": 160, "flash": 2097152, "heap": 33000, "heap_max_block": 21000, "uptime": int(time.time() - self.t0) + 5000, "reset_reason": "Power On",
                "lang": self.lang, "report_interval": self.interval, "migrated": "",
                "wifi": self.wifi_status(),
                "efr32": {"mode": "running", "rx_bytes": 0, "tx_bytes": 0, "bridge": {"on": self.bridge, "port": 8888 if self.bridge else 0, "client": "192.168.1.30" if self.bridge and self.a.client else ""}},
                "zigbee": z, "update": self.update(), "names": self.names_status(), "relay": self.relay()}

    def relay(self):
        on, link = self.relay_on, self.a.link
        used = {"hellos": 5, "welcomes": 5, "hello_ago": 5400,
                "sent": 14, "failed": 1, "heard": 22, "used_ago": 20 if link == "used" else 5400} if link in ("used", "lost") else {}
        at = {"bridge": self.a.at} if link and on and self.a.at else {}
        return {"on": on, "key": bool(link), "linked": on and link in ("used", "ready"), **at, **used}

    def post(self, path, b):
        act = b.get("action")
        if path == "/api/settings":
            self.interval = b.get("report_interval", self.interval)
            self.lang = b.get("lang", self.lang)
            if "signed_only" in b:
                if self.a.fail:
                    return 500, {"error": "save_failed"}
                self.signed_only = b["signed_only"]
            if "relay" in b:
                if self.a.fail:
                    return 500, {"error": "save_failed"}
                self.relay_on = b["relay"]
            if "channel" in b:
                if self.a.fail:
                    return 409, {"error": "busy"}
                self.channel, self.offer, self.checked = b["channel"], False, 0
                self.up, self.up_at, self.up_err = "checking", time.time(), ""
            if "hostname" in b:
                if self.a.fail:
                    return 500, {"error": "save_failed"}
                self.hostname = b["hostname"]
        elif path == "/api/wifi":
            self.join_wifi(b.get("ssid", ""), b.get("password", ""))
        elif path in ("/api/restart", "/api/factory-reset"):
            if self.a.fail:
                return 500, {"error": "failed"}
            self.gone = time.time() + 6
            self.t0 = time.time() - 5000
        elif path == "/api/efr32" and act == "reset":
            was = self.state
            self.go("starting", 1.2, lambda: self.end("no_answer") if self.a.fail else self.end(was))
        elif path == "/api/efr32" and self.a.fail:
            return 500, {"error": "failed"}
        elif path == "/api/efr32" and act in ("bridge_on", "bridge_off"):
            self.bridge = act == "bridge_on"
            if self.bridge:
                self.was, self.state = self.state, "off"
            else:
                self.go("starting", 1.2, lambda: self.end(self.was))
        elif path == "/api/zigbee" and act == "join":
            join = lambda: self.go("joining", 3, lambda: self.end("no_network", "join_failed") if self.a.fail else self.end("online"))
            if "index" in b:
                join()
            else:
                def search():
                    self.search_at = time.time()
                    if self.a.closed:
                        self.go("scanning", 32, lambda: self.end("no_network", "not_open"))
                    else:
                        self.go("scanning", 8, join)
                old, self.error = self.error == "was_coordinator", ""
                if old:
                    self.go("leaving", 1.5, search)
                else:
                    search()
        elif path == "/api/zigbee" and act == "leave":
            self.map_at = self.ok = self.failed = 0
            self.a.alone = self.a.silent = False
            self.go("leaving", 1.5, lambda: self.end("no_network"))
        elif path == "/api/zigbee" and act == "ping":
            if self.state != "online":
                return 409, {"error": "not_now"}
            self.ping_id, self.ping_at = self.ping_id + 1, time.time()
        elif path == "/api/zigbee" and act == "report":
            self.pending = time.time() + 2
            state = self.state

            def done():
                self.state = state
                if self.a.fail:
                    self.failed += 1
                else:
                    self.ok, self.last = self.ok + 1, time.time()
            self.go(state, 2, done)
        elif path == "/api/update":
            self.up, self.up_at, self.up_err, self.by_hand = "checking" if act == "check" else "downloading", time.time(), "", True
        elif path == "/api/names" and act == "forget":
            self.names, self.kept = {"rev": self.names["rev"] + 1, "host": ""}, []
        elif path == "/api/names":
            host = b.get("host") or self.names["host"]
            self.asking = {"host": host, "password": b.get("password") or (self.password if host == self.names["host"] else ""), "node": b.get("node"),
                           "until": time.time() + (3 if host.endswith(".1") else 6 if len(self.nodes) > 70 and act == "read" else 1.2)}
        elif path == "/api/map":
            if self.state != "online":
                return 409, {"error": "not_now"}
            self.map_at = time.time()
        return 200, {"ok": True}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, kind="application/json", any_page=False):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Cache-Control", "no-store")
        if any_page:
            self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def away(self):
        # Restarting: it takes the connection and says nothing.
        if time.time() < DEV.gone:
            self.close_connection = True
            return True

    def do_GET(self):
        if self.away():
            return
        DEV.tick()
        if self.path == "/api/status":
            self.reply(200, DEV.status())
        elif self.path == "/api/reach":
            self.reply(200, {"via": DEV.wifi["via"], **({"product": "NamiBridge32", "name": DEV.a.bridge} if DEV.a.bridge else {"product": "ZigRouter", "name": DEV.hostname or "zigrouter-7c2e"}), "version": DEV.version}, any_page=True)
        elif self.path == "/api/wifi/scan":
            DEV.scan_at = DEV.scan_at or time.time()
            if time.time() - DEV.scan_at < 2:
                return self.reply(200, {"scanning": True})
            DEV.scan_at = 0
            self.reply(200, {"scanning": False, "networks": [{"ssid": s, "rssi": r, "secure": k} for s, r, k in DEV.NETS]})
        elif self.path == "/api/names":
            self.reply(200, {"rev": DEV.names["rev"], "names": DEV.kept})
        elif self.path == "/api/map":
            self.reply(200, DEV.map())
        elif self.path == "/api/log":
            self.reply(200, b"    0.001 boot  mock\n", "text/plain; charset=utf-8")
        elif self.path == "/":
            r = subprocess.run([sys.executable, str(ROOT / "tools/build_web.py"), "--out", str(OUT), "--quick"], capture_output=True, text=True)
            self.reply(200, (OUT / "index.html").read_bytes() if not r.returncode else r.stderr.encode(),
                       "text/html; charset=utf-8" if not r.returncode else "text/plain")
        else:
            self.reply(404, {})

    def do_POST(self):
        if self.away():
            return
        DEV.tick()
        raw = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if self.headers.get("Origin") not in (None, "http://" + self.headers.get("Host", "")):
            return self.reply(403, {"error": "other_page"})
        if self.path == "/api/firmware":
            # The file's own first byte decides, past the form's header.
            image = raw.partition(b"\r\n\r\n")[2].rpartition(b"\r\n--")[0]
            if DEV.a.fail or image[:1] not in (b"\xe9", b"\x1f"):
                return self.reply(400, {"error": "verify_failed" if DEV.a.fail else "not_firmware"})
            why = verdict(image) if DEV.signed_only else ""
            if why:
                return self.reply(400, {"error": why})
            DEV.gone, DEV.t0, DEV.own = time.time() + 6, time.time() - 5000, bool(verdict(image))
            return self.reply(200, {"ok": True, "size": len(image)})
        self.reply(*DEV.post(self.path, json.loads(raw or b"{}")))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--port", type=int, default=8099)
    p.add_argument("--state", default="online")
    p.add_argument("--nodes", type=int, default=24)
    p.add_argument("--fail", action="store_true")
    p.add_argument("--closed", action="store_true")
    p.add_argument("--update", action="store_true")
    p.add_argument("--auto", type=float, default=0)
    p.add_argument("--bridge", default="")
    p.add_argument("--at", default="")
    p.add_argument("--link", default="", choices=("", "ready", "used", "lost"))
    for flag in ("--hotspot", "--silent", "--alone", "--client", "--own", "--limited", "--beta", "--old"):
        p.add_argument(flag, action="store_true")
    DEV = Device(p.parse_args())
    print("http://127.0.0.1:%d/" % DEV.a.port, flush=True)
    ThreadingHTTPServer(("127.0.0.1", DEV.a.port), Handler).serve_forever()
