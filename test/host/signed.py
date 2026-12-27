# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes firmware files for test/host/main.cpp: signed with a key made up for
this run, with another one, and not at all. python3 signed.py DIR"""
import random
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import sign  # noqa: E402

out = Path(sys.argv[1])
for name in ("ours", "theirs"):
    sign.openssl("genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:3072", "-out", str(out / (name + ".pem")))
public = sign.public_of(out / "ours.pem").decode()
(out / "public.pem").write_text(public)
(out / "signing_key.h").write_text('#pragma once\nstatic const char SIGNING_KEY[] = R"PEM(%s)PEM";\n' % public)

# As the core lays an image out: the boot loader, 0xAA up to 0x1000, the firmware.
r = random.Random(1)
part = lambda n: struct.pack("<II", 0x40100000, n) + bytes(r.choices(b"firmware", k=n))
boot = b"\xe9\x02\x03\x30" + bytes(4) + part(3424) + part(40)
body = b"\xe9\x03\x03\x30" + bytes(4) + part(1200) + part(40) + part(60000)
image = boot + b"\xaa" * (0x1000 - len(boot)) + body + bytes(13)
files = {"plain": image, "ours": sign.signed_bin(image, out / "ours.pem"), "theirs": sign.signed_bin(image, out / "theirs.pem")}
for name, data in files.items():
    key = None if name == "plain" else out / (name + ".pem")
    (out / (name + ".bin")).write_bytes(data)
    (out / (name + ".bin.gz")).write_bytes(sign.packed(data, key))
    # What the tool says of its own files, and what anyone else unpacks.
    want = {"plain": "unsigned", "ours": "", "theirs": "bad_signature"}[name]
    for n in (name + ".bin", name + ".bin.gz"):
        said = sign.verdict((out / n).read_bytes(), out / "public.pem")
        print("%s tools/sign.py on %s: %s" % ("ok  " if said == want else "FAIL", n, said or "official"))
        if said != want:
            sys.exit(1)
    if subprocess.run(["gunzip", "-c", str(out / (name + ".bin.gz"))], capture_output=True).stdout != data:
        sys.exit("FAIL gunzip doesn't give %s.bin back" % name)
