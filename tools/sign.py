#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sign a firmware image, or tell whether a file is signed.

  python3 tools/sign.py firmware.bin OUT.bin     also writes OUT.bin.gz
  python3 tools/sign.py --check FILE...

The signature is RSA-3072 (PKCS #1 v1.5) over the SHA-256 of the whole file
but the signature itself: 4 bytes "ZR", 384, and the 384 bytes after them.
src/zr_signature.cpp looks for it in the same places:

  .bin     right before 0x1000, in the room behind the boot loader
  .bin.gz  in the extra field of the gzip header, which unpackers skip

It can't go at the end, where the core's own signing puts it: the boot loader
takes a .gz's last four bytes for its unpacked size, and versions up to 0.5.5
would write 4 KB of the new firmware and stop there.

The key is ~/.secret/zigrouter-signing_key_rsa3072.pem (ZR_SIGNING_KEY for
another one). It is never made up: its public half, certs/signing_key_public.pem,
is in every build. The same file signed twice comes out the same.
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PUBLIC = ROOT / "certs/signing_key_public.pem"
LENGTH = 384
MARK = b"ZR" + struct.pack("<H", LENGTH)
IN_BIN = 0x1000 - len(MARK) - LENGTH
IN_GZ = 12


def private_key():
    return Path(os.environ.get("ZR_SIGNING_KEY", str(Path.home() / ".secret/zigrouter-signing_key_rsa3072.pem")))


def openssl(*args, data=None):
    r = subprocess.run(["openssl", *args], input=data, capture_output=True)
    if r.returncode:
        raise SystemExit("sign: openssl %s failed: %s" % (args[0], r.stderr.decode(errors="replace").strip()))
    return r.stdout


def public_of(key):
    return openssl("pkey", "-in", str(key), "-pubout")


def place(data):
    return IN_GZ if data[:1] == b"\x1f" else IN_BIN


def digest(data):
    at = place(data)
    return hashlib.sha256(data[:at] + data[at + len(MARK) + LENGTH:]).digest()


def signed(data, key):
    """The file with its signature in the place that was kept for it."""
    at = place(data)
    # The digest goes in as it is: openssl puts the SHA-256 header before it.
    s = openssl("pkeyutl", "-sign", "-inkey", str(key), "-pkeyopt", "digest:sha256", data=digest(data))
    if len(s) != LENGTH:
        raise SystemExit("sign: the key isn't RSA-3072")
    return data[:at] + MARK + s + data[at + len(MARK) + LENGTH:]


def signed_bin(data, key):
    if data[:1] != b"\xe9" or data[0x1000:0x1001] != b"\xe9":
        raise SystemExit("sign: not an ESP8266 image with its boot loader")
    if set(data[IN_BIN:0x1000]) != {0xAA}:
        raise SystemExit("sign: no room behind the boot loader, or signed already")
    return signed(data, key)


def packed(data, key=None):
    """data as a .gz that is the same each time, signed when there is a key."""
    c = zlib.compressobj(9, zlib.DEFLATED, -zlib.MAX_WBITS)
    room = struct.pack("<H", len(MARK) + LENGTH) + bytes(len(MARK) + LENGTH) if key else b""
    gz = b"\x1f\x8b\x08" + (b"\x04" if key else b"\x00") + bytes(4) + b"\x02\xff" + room
    gz += c.compress(data) + c.flush() + struct.pack("<II", zlib.crc32(data), len(data))
    return signed(gz, key) if key else gz


def verdict(data, public=PUBLIC):
    """What a device says to the file: "" when the project signed it."""
    at = place(data)
    if data[at:at + len(MARK)] != MARK:
        return "unsigned"
    with tempfile.NamedTemporaryFile() as s:
        s.write(data[at + len(MARK):at + len(MARK) + LENGTH])
        s.flush()
        r = subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-inkey", str(public), "-pkeyopt", "digest:sha256", "-sigfile", s.name],
                           input=digest(data), capture_output=True)
    return "bad_signature" if r.returncode else ""


def main(args):
    if len(args) > 1 and args[0] == "--check":
        found = [(verdict(Path(n).read_bytes()), n) for n in args[1:]]
        for why, n in found:
            print("%-13s %s" % (why or "official", n))
        return 1 if any(why for why, _ in found) else 0
    if len(args) != 2 or not args[1].endswith(".bin"):
        sys.exit(__doc__)
    key = private_key()
    if not key.exists():
        sys.exit("sign: there is no key at %s" % key)
    image = signed_bin(Path(args[0]).read_bytes(), key)
    Path(args[1]).write_bytes(image)
    Path(args[1] + ".gz").write_bytes(packed(image, key))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
