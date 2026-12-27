#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Talk ASH + EZSP to the EFR32's NCP firmware through ZigRouter's bridge.

Opens the serial bridge, resets the EFR32 into its application, performs
the ASH reset handshake and asks the NCP for its EZSP and stack versions.
A development aid, and the reference for the host in the ESP8266 firmware.
"""
import argparse
import json
import socket
import sys
import time
import urllib.request

FLAG, ESC, XON, XOFF, SUB, CAN = 0x7E, 0x7D, 0x11, 0x13, 0x18, 0x1A
RESERVED = {FLAG, ESC, XON, XOFF, SUB, CAN}


def api(host, action, **kw):
    body = json.dumps(dict(action=action, **kw)).encode()
    req = urllib.request.Request("http://%s/api/efr32" % host, data=body,
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=10) as r:
        return json.loads(r.read())


def crc_ccitt(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def randomize(data):
    out, r = bytearray(), 0x42
    for b in data:
        out.append(b ^ r)
        r = (r >> 1) ^ 0xB8 if r & 1 else r >> 1
    return bytes(out)


def stuff(frame):
    out = bytearray()
    for b in frame:
        if b in RESERVED:
            out += bytes([ESC, b ^ 0x20])
        else:
            out.append(b)
    return bytes(out)


class Ash:
    def __init__(self, sock, log):
        self.s = sock
        self.log = log
        self.buf = bytearray()
        self.tx_num = 0   # frmNum of the next DATA we send
        self.rx_num = 0   # frmNum of the next DATA we expect

    def _bytes(self, t):
        self.s.settimeout(t)
        try:
            return self.s.recv(1024)
        except socket.timeout:
            return b""

    def frames(self, t):
        """Yield complete, CRC-checked frames for up to t seconds."""
        end = time.time() + t
        while time.time() < end:
            d = self._bytes(0.05)
            for b in d:
                if b in (XON, XOFF):
                    continue
                if b == CAN:
                    self.buf.clear()
                    continue
                if b == FLAG:
                    raw, self.buf = bytes(self.buf), bytearray()
                    if len(raw) < 3:
                        continue
                    f = bytearray()
                    esc = False
                    for c in raw:
                        if esc:
                            f.append(c ^ 0x20)
                            esc = False
                        elif c == ESC:
                            esc = True
                        else:
                            f.append(c)
                    if crc_ccitt(f[:-2]) != (f[-2] << 8 | f[-1]):
                        self.log("bad CRC: %s" % f.hex())
                        continue
                    yield bytes(f[:-2])
                else:
                    self.buf.append(b)

    def send(self, frame):
        crc = crc_ccitt(frame)
        self.s.sendall(stuff(frame + bytes([crc >> 8, crc & 0xFF])) + bytes([FLAG]))

    def reset(self):
        self.s.sendall(bytes([CAN]))
        self.send(bytes([0xC0]))
        for f in self.frames(5):
            if f[0] == 0xC1:
                self.log("RSTACK: ASH version %d, reset code 0x%02x" % (f[1], f[2]))
                return True
            self.log("while waiting for RSTACK: %s" % f.hex())
        return False

    def request(self, payload, t=2.0):
        ctrl = (self.tx_num << 4) | self.rx_num
        self.send(bytes([ctrl]) + randomize(payload))
        self.tx_num = (self.tx_num + 1) & 7
        for f in self.frames(t):
            c = f[0]
            if c & 0x80 == 0:                       # DATA
                num = (c >> 4) & 7
                if num != self.rx_num:
                    self.log("unexpected frame number %d" % num)
                self.rx_num = (num + 1) & 7
                self.send(bytes([0x80 | self.rx_num]))  # ACK
                yield randomize(f[1:])
            elif c & 0xE0 == 0x80:
                pass                                 # ACK
            elif c & 0xE0 == 0xA0:
                self.log("NAK from the NCP")
            elif c == 0xC2:
                self.log("ERROR frame, code 0x%02x" % f[2])
                return


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("host", help="ZigRouter's address")
    ap.add_argument("--port", type=int, default=8888)
    a = ap.parse_args()

    def log(m):
        print("ezsp_probe: " + m, flush=True)

    api(a.host, "bridge_on", port=a.port)
    time.sleep(0.5)
    s = socket.create_connection((a.host, a.port), timeout=5)
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    try:
        api(a.host, "reset")
        time.sleep(1.5)
        ash = Ash(s, log)
        boot = ash._bytes(0.5)
        if boot:
            log("bytes before the handshake: %s" % boot[:64].hex())
        if not ash.reset():
            log("no RSTACK from the NCP")
            return 1
        seq = 0
        # The first version command always goes in the legacy frame format.
        want = 13
        for resp in ash.request(bytes([seq, 0x00, 0x00, want])):
            log("version reply (legacy format): %s" % resp.hex())
            proto = resp[3] if len(resp) > 3 else None
            break
        else:
            log("no reply to the version command")
            return 1
        log("EZSP protocol version %s, stack type %s, stack version 0x%04x" % (
            proto, resp[4], resp[5] | resp[6] << 8))
        seq += 1
        for resp in ash.request(bytes([seq, 0x00, 0x01, 0x00, 0x00, proto])):
            log("version reply (extended format): %s" % resp.hex())
            break
        seq += 1
        for resp in ash.request(bytes([seq, 0x00, 0x01, 0xAA, 0x00, 0x11])):
            log("getValue(VERSION_INFO) raw reply: %s" % resp.hex())
            break
        seq += 1
        for resp in ash.request(bytes([seq, 0x00, 0x01, 0x18, 0x00])):
            log("networkState raw reply: %s" % resp.hex())
            break
        return 0
    finally:
        s.close()
        api(a.host, "bridge_off")


if __name__ == "__main__":
    sys.exit(main())
