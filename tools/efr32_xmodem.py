#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Upload a GBL to the EFR32's Gecko bootloader through ZigRouter.

ZigRouter's serial bridge lends the EFR32's UART to one TCP client; this
script turns it on, resets the EFR32 into its bootloader (UART XMODEM,
115200), sends the file with XMODEM-CRC and reports what the bootloader
says. Then it resets the EFR32 back into its application.

  --ncp     fetches the NCP firmware that ZigRouter needs from GitHub and
            sends that. It has to be the very file whose SHA-256 is below.
  --probe   sends an unsigned GBL with a header, an application tag and
            an end tag but no program data, which shows how the bootloader
            treats unsigned images without writing anything to flash.
  --bad-crc with --probe gives that image a wrong end-tag CRC, to see
            whether the bootloader checks the end tag as the block arrives.
"""
import argparse
import hashlib
import json
import re
import socket
import struct
import sys
import time
import urllib.error
import urllib.request
import zlib

SOH, EOT, ACK, NAK, CAN = 0x01, 0x04, 0x06, 0x15, 0x18

# EmberZNet 9.1.2.0 at 115200 baud, a GBL signed by ITead despite its name.
NCP_URL = ("https://raw.githubusercontent.com/xsp1989/zigbeeFirmware/f0cac398c30dacc60277a761ea1cba9089d78e11/"
           "firmware/ZigbeeBridge_SM-011-signed/EZSP/ncp_uart_sw-9.1.2.0_115200.ota")
NCP_SHA256 = "10c25f918cb6f45d8bb3e71dc46577e8cec25568b53f9e234f83d89aa09648be"


def fetch_ncp():
    try:
        with urllib.request.urlopen(NCP_URL, timeout=60) as r:
            data = r.read()
    except (urllib.error.URLError, TimeoutError) as e:
        sys.exit("efr32_xmodem: the firmware can't be fetched (%s).\nDownload it in a browser and give the file's name instead of --ncp:\n%s"
                 % (getattr(e, "reason", e), NCP_URL))
    if hashlib.sha256(data).hexdigest() != NCP_SHA256:
        sys.exit("efr32_xmodem: what GitHub sent isn't the expected file; nothing was changed")
    return data


def api(host, action, **kw):
    body = json.dumps(dict(action=action, **kw)).encode()
    req = urllib.request.Request("http://%s/api/efr32" % host, data=body,
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=10) as r:
        return json.loads(r.read())


def probe_gbl(bad_crc=False):
    # Header (version 3, type 0: neither encrypted nor signed), an
    # APPLICATION tag (type Zigbee, version 0) and the end tag: no program
    # tags, so the bootloader has nothing to write.
    header = struct.pack("<III", 0x03A617EB, 8, 0x03000000) + struct.pack("<I", 0)
    app = struct.pack("<II", 0xF40A0AF4, 28) + struct.pack("<III", 1, 0, 0) + bytes(16)
    end_head = struct.pack("<II", 0xFC0404FC, 4)
    crc = zlib.crc32(header + app + end_head) & 0xFFFFFFFF
    if bad_crc:
        crc ^= 0xFFFFFFFF
    return header + app + end_head + struct.pack("<I", crc)


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


class Link:
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=5)
        self.text = bytearray()

    def read(self, t, token=None):
        """What comes in t seconds, or up to the token."""
        self.s.settimeout(0.05)
        out = bytearray()
        end = time.time() + t
        while time.time() < end and not (token and token in out):
            try:
                d = self.s.recv(1024)
                if d:
                    out += d
            except socket.timeout:
                pass
        self.text += out
        return bytes(out)

    def wait_for(self, token, t):
        end = time.time() + t
        buf = bytearray()
        while time.time() < end:
            buf += self.read(0.1, token)
            if token in buf:
                return bytes(buf)
        return bytes(buf)

    def send(self, data):
        self.s.sendall(data)


def xmodem_send(link, data, log):
    # Wait for the receiver's 'C' (CRC mode).
    got = link.wait_for(b"C", 10)
    if b"C" not in got:
        log("no XMODEM start from the bootloader: %r" % got[-200:])
        return False
    blocks = [data[i:i + 128] for i in range(0, len(data), 128)]
    for n, blk in enumerate(blocks, 1):
        blk = blk.ljust(128, b"\xff")
        frame = bytes([SOH, n & 0xFF, 0xFF - (n & 0xFF)]) + blk + struct.pack(">H", crc16(blk))
        for attempt in range(10):
            link.send(frame)
            resp = link.wait_for(bytes([ACK]), 3)
            if ACK in resp:
                break
            if CAN in resp:
                log("block %d cancelled by the bootloader: %r" % (n, resp[-200:]))
                return False
            # NAK or silence: send the block again.
        else:
            log("block %d: no ACK after 10 tries" % n)
            return False
        if n % 64 == 0 or n == len(blocks):
            log("sent block %d/%d" % (n, len(blocks)))
    link.send(bytes([EOT]))
    link.wait_for(bytes([ACK]), 3)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("host", help="ZigRouter's address")
    ap.add_argument("gbl", nargs="?", help="GBL file to upload")
    ap.add_argument("--ncp", action="store_true", help="fetch and upload the NCP firmware ZigRouter needs")
    ap.add_argument("--probe", action="store_true", help="upload an empty unsigned GBL")
    ap.add_argument("--bad-crc", action="store_true", help="with --probe: give the end tag a wrong CRC")
    ap.add_argument("--port", type=int, default=8888)
    ap.add_argument("--stay", action="store_true", help="leave the EFR32 in its bootloader afterwards")
    a = ap.parse_args()
    if a.probe + a.ncp + bool(a.gbl) != 1:
        ap.error("give a GBL file, --ncp or --probe")
    data = probe_gbl(a.bad_crc) if a.probe else fetch_ncp() if a.ncp else open(a.gbl, "rb").read()
    try:
        return upload(a, data)
    except OSError as e:
        sys.exit("efr32_xmodem: %s doesn't answer as ZigRouter does (%s).\n"
                 "Check the address and that nothing else is running on it, then run this again." % (a.host, getattr(e, "reason", None) or e))
    except KeyboardInterrupt:
        sys.exit("efr32_xmodem: stopped. If the upload had begun, run this again: the module has no firmware until one is complete.")


def upload(a, data):
    def log(m):
        print("efr32_xmodem: " + m, flush=True)

    api(a.host, "bridge_on", port=a.port)
    time.sleep(0.5)
    link = Link(a.host, a.port)
    ok = False
    try:
        link.read(0.3)
        api(a.host, "bootloader")
        banner = link.wait_for(b"BL >", 3)
        if b"BL >" not in banner:
            link.send(b"\r\n")
            banner += link.wait_for(b"BL >", 3)
        log("bootloader: %s" % banner.decode("latin1").strip().replace("\r\n", " | "))
        if b"BL >" not in banner:
            log("no bootloader menu; giving up")
            return 1
        mark = len(link.text)
        link.send(b"1")
        ok = xmodem_send(link, data, log)
        link.wait_for(b"BL >", 4)
        tail = bytes(link.text[mark:])
        # Show the bootloader's words; XMODEM control bytes as <xx>.
        shown = "".join(chr(b) if 32 <= b < 127 else ("|" if b == 10 else "" if b == 13 else "<%02x>" % b) for b in tail)
        shown = re.sub(r"((<[0-9a-f]{2}>)\2+)", lambda m: "%s x%d" % (m.group(2), len(m.group(1)) // 4), shown)
        log("bootloader said: %s" % shown)
        low = tail.decode("latin1").lower()
        if "aborted" in low or "error" in low or "complete" not in low:
            ok = False
    finally:
        if not a.stay:
            api(a.host, "reset")
            log("EFR32 reset into its application")
        link.s.close()
        api(a.host, "bridge_off")
    log("result: %s" % ("accepted" if ok else "refused"))
    return 0 if ok else 2


if __name__ == "__main__":
    sys.exit(main())
