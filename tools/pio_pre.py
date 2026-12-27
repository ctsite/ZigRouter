# SPDX-License-Identifier: GPL-3.0-or-later
# PlatformIO pre-build script: the firmware version, and the web page and the
# project's public key and the update server's roots as generated headers in
# the build directory (never in the source tree). ZR_RELEASE is for
# tools/release.py, which signs what comes out; every other build knows that it
# isn't an official one.
import base64
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

Import("env")  # noqa: F821  (provided by PlatformIO)

root = Path(env.subst("$PROJECT_DIR"))  # noqa: F821
gen = Path(env.subst("$PROJECT_BUILD_DIR")) / "generated"  # noqa: F821

version = (root / "version.txt").read_text().strip()
try:
    sha = subprocess.run(["git", "-C", str(root), "rev-parse", "--short=7", "HEAD"],
                         capture_output=True, text=True, check=True).stdout.strip()
    dirty = subprocess.run(["git", "-C", str(root), "status", "--porcelain", "--untracked-files=no"],
                           capture_output=True, text=True, check=True).stdout.strip()
    build = sha + ("-dirty" if dirty else "")
    date = subprocess.run(["git", "-C", str(root), "log", "-1", "--format=%cd", "--date=format:%Y%m%d"],
                          capture_output=True, text=True, check=True).stdout.strip()
except Exception:
    build, date = "unknown", ""

rc = subprocess.run([sys.executable, str(root / "tools/build_web.py"),
                     "--out", str(gen / "web"), "--header", str(gen / "web_page.h")]
                    + ["--strict"] * bool(os.environ.get("ZR_RELEASE"))).returncode
if rc:
    sys.exit("The web page did not build; see the message above.")

key = (root / "certs/signing_key_public.pem").read_text()
header = "#pragma once\n#include <Arduino.h>\nstatic const char SIGNING_KEY[] PROGMEM = R\"PEM(%s)PEM\";\n" % key
if not (gen / "signing_key.h").exists() or (gen / "signing_key.h").read_text() != header:
    (gen / "signing_key.h").write_text(header)


def element(data, at):
    """Where the DER element at this place starts, its content and its end."""
    size, start = data[at + 1], at + 2
    if size & 0x80:
        start += size & 0x7F
        size = int.from_bytes(data[at + 2:start], "big")
    return at, start, start + size


def name_of(der):
    """The subject of a root, as it stands in the certificate."""
    at = element(der, element(der, 0)[1])[1]  # into the certificate, then into what is signed
    parts = []
    while len(parts) < 6:  # version, serial, algorithm, issuer, validity, subject
        start, _, at = element(der, at)
        parts.append(der[start:at])
    if parts[3] != parts[5] or len(parts[5]) < 32:
        sys.exit("certs/update_roots.pem has a certificate that isn't a root's own")
    return parts[5]


def bytes_of(data):
    return ",".join(str(b) for b in data)


roots = [base64.b64decode(p) for p in re.findall(
    "-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", (root / "certs/update_roots.pem").read_text(), re.S)]
header = "#pragma once\n#include <Arduino.h>\n"
for i, der in enumerate(roots):
    header += "static const uint8_t UPDATE_ROOT_%d[] PROGMEM = {%s};\n" % (i, bytes_of(der))
header += "// name: the SHA-256 of the root's name\nstatic const struct { uint8_t name[32]; const uint8_t *der; uint16_t size; } UPDATE_ROOTS[] PROGMEM = {\n"
for i, der in enumerate(roots):
    header += "  {{%s}, UPDATE_ROOT_%d, %d},\n" % (bytes_of(hashlib.sha256(name_of(der)).digest()), i, len(der))
header += "};\n"
if not (gen / "update_roots.h").exists() or (gen / "update_roots.h").read_text() != header:
    (gen / "update_roots.h").write_text(header)

env.Append(  # noqa: F821
    CPPPATH=[str(gen)],
    CPPDEFINES=[("ZR_VERSION", '\\"%s\\"' % version), ("ZR_BUILD", '\\"%s\\"' % build),
                ("ZR_DATE", '\\"%s\\"' % date), ("ZR_OFFICIAL", 1 if os.environ.get("ZR_RELEASE") else 0)],
)
