#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the web UI into one gzipped HTML file and a C header.

web/src/index.html is the template: /*@CSS@*/ takes web/src/style.css,
/*@JS@*/ takes the language registry, every string table, web/src/map.js
and web/src/app.js. Terser shortens the names in the script and zopfli packs
the page; both run in Node.js from pinned archives, fetched once into the
build directory's downloads/. Without Node.js or a network the page is only
larger, with a warning, unless --strict asks for both. --quick leaves zopfli
out. The same source gives the same bytes. The page is written as
web/dist/index.html(.gz); with --header, also as a PROGMEM array for the
firmware. The build fails when the gzipped page exceeds the budget, when
a string table differs from the default language's in keys or
placeholders, or when the script asks for a key the tables lack.
"""
import argparse
import base64
import gzip
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUDGET = 64 * 1024  # gzipped bytes

# Archive at npm, its SHA-512, and the files of it that tools/shrink_page.mjs runs.
NPM = "https://registry.npmjs.org/"
TOOLS = {
    "terser": ("terser/-/terser-5.51.4.tgz", "VPi1CkDvCWLGUVIToctNBG+NdHbSXwOPjHJnQ3pdB0XknaldnI76wSkAFOGxV2ZdkzOP5d6gpQ5c58XvDghRvw==",
               ("bundle.min.js",)),
    "zopfli": ("@gfx/zopfli/-/zopfli-1.0.15.tgz", "7mBgpi7UD82fsff5ThQKet0uBTl4BYerQuc+/qA1ELTwWEiIedRTcD3JgiUu9wwZ2kytW8JOb165rSdAt8PfcQ==",
               ("index.js", "libzopfli.js", "libzopfli-wasm.json")),
}
DOWNLOADS = Path(os.environ.get("ZR_WEB_DOWNLOADS", Path.home() / "esp/build/zigrouter/downloads"))


def fail(msg):
    print("build_web: " + msg, file=sys.stderr)
    sys.exit(1)


def minify(text):
    out = []
    for line in text.splitlines():
        s = line.strip()
        if not s or s.startswith("//"):
            continue
        out.append(s)
    return "\n".join(out)


def minify_css(css):
    """No comments, and no spaces where CSS needs none. What is in quotes stays,
    and so does a space before a colon, which means something in a selector."""
    parts = re.split(r"""("[^"]*"|'[^']*'|/\*.*?\*/)""", css, flags=re.S)
    for i, p in enumerate(parts):
        if p.startswith("/*"):
            parts[i] = ""
        elif p[:1] not in ('"', "'"):
            p = re.sub(r"\s*([{};,])\s*", r"\1", re.sub(r"\s+", " ", p))
            parts[i] = re.sub(r": ", ":", p).replace(";}", "}")
    return "".join(parts).strip()


def tool_files(name):
    """What Node.js runs, out of the pinned archive."""
    path, sha512, files = TOOLS[name]
    at = DOWNLOADS / path.rsplit("/", 1)[1]
    data = at.read_bytes() if at.exists() else None
    if data is None:
        with urllib.request.urlopen(NPM + path, timeout=60) as r:
            data = r.read()
    if base64.b64encode(hashlib.sha512(data).digest()).decode() != sha512:
        fail("%s isn't the pinned one%s" % (at.name, "; delete %s" % at if at.exists() else ""))
    if not at.exists():
        at.parent.mkdir(parents=True, exist_ok=True)
        part = at.with_name("%s.%d" % (at.name, os.getpid()))  # several builds may run at once
        part.write_bytes(data)
        os.replace(part, at)
    with tarfile.open(fileobj=io.BytesIO(data)) as z:
        return {n: z.extractfile("package/dist/" + n).read().decode("utf-8") for n in files}


def shrink(name, text, strict):
    """What the tool makes of it, or None without Node.js or a way to fetch it."""
    node = shutil.which("node")
    try:
        if not node:
            raise OSError("Node.js isn't installed")
        files = tool_files(name)
    except (OSError, tarfile.TarError) as e:
        if strict:
            fail("no %s: %s" % (name, e))
        print("build_web: warning: a larger page, without %s: %s" % (name, e), file=sys.stderr)
        return None
    r = subprocess.run([node, str(ROOT / "tools/shrink_page.mjs")], input=json.dumps({"tool": name, "files": files, "text": text}),
                       capture_output=True, text=True, encoding="utf-8")
    if r.returncode or not r.stdout:
        fail("%s:\n  %s" % (name, r.stderr.strip()[-900:]))
    return r.stdout


def pack(raw, quick, strict):
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", compresslevel=9, mtime=0, filename="") as gz:
        gz.write(raw)
    small = None if quick else shrink("zopfli", raw.decode("utf-8"), strict)
    gzb = min(buf.getvalue(), base64.b64decode(small), key=len) if small else buf.getvalue()
    if gzip.decompress(gzb) != raw:
        fail("the page doesn't come out of its gzip as it went in")
    return gzb


def load_i18n(langs_wanted, folder="ui"):
    reg = json.loads((ROOT / "i18n/languages.json").read_text(encoding="utf-8"))
    default = reg["default"]
    langs = [l for l in reg["languages"] if not langs_wanted or l["code"] in langs_wanted]
    if not any(l["code"] == default for l in langs):
        fail("the default language %s must be built in" % default)
    tables = {}
    for l in langs:
        p = ROOT / "i18n" / folder / (l["code"] + ".json")
        tables[l["code"]] = json.loads(p.read_text(encoding="utf-8"))
    base = tables[default]
    ph = re.compile(r"\{(\w+)\}")
    for code, t in tables.items():
        missing = sorted(set(base) - set(t))
        extra = sorted(set(t) - set(base))
        if missing or extra:
            fail("%s.json: missing %s, extra %s" % (code, missing, extra))
        for k in base:
            if sorted(ph.findall(base[k])) != sorted(ph.findall(t[k])):
                fail("%s.json: placeholders of %r differ from %s.json" % (code, k, default))
    return reg, default, langs, tables


def build(langs_wanted, quick=False, strict=False):
    reg, default, langs, tables = load_i18n(langs_wanted)
    src = ROOT / "web/src"
    html = (src / "index.html").read_text(encoding="utf-8")
    css = (src / "style.css").read_text(encoding="utf-8")
    js = "\n".join((src / f).read_text(encoding="utf-8") for f in ("map.js", "app.js"))

    used = set(re.findall(r"\b[tT]\(\s*'([a-zA-Z0-9_.]+)'", js))
    unknown = sorted(used - set(tables[default]))
    if unknown:
        fail("app.js asks for keys no table has: %s" % unknown)
    unused = sorted(k for k in tables[default] if k not in used and ("'" + k + "'") not in js)
    if unused:
        fail("keys no script uses: %s" % unused)

    meta = [{k: l[k] for k in ("code", "label", "name", "html", "match", "font")} for l in langs]
    data = "const LANGS=%s;const DEFLANG=%s;const STR=%s;\n" % (
        json.dumps(meta, ensure_ascii=False, separators=(",", ":")),
        json.dumps(default),
        json.dumps(tables, ensure_ascii=False, separators=(",", ":")),
    )
    script = "(function(){\n" + data + js + "\n})();"  # in one function, so that every name may be shortened
    page = html.replace("/*@CSS@*/", minify_css(css)).replace("/*@JS@*/", shrink("terser", script, strict) or minify(script))
    page = page.replace("@LANG@", next(l["html"] for l in langs if l["code"] == default))
    raw = page.encode("utf-8")
    gzb = pack(raw, quick, strict)
    if len(gzb) > BUDGET:
        fail("page is %d bytes gzipped, over the %d byte budget" % (len(gzb), BUDGET))
    return raw, gzb


def write_header(path, gzb):
    lines = ["// Generated by tools/build_web.py. Do not edit.", "#pragma once",
             "#include <Arduino.h>",
             "static const size_t WEB_PAGE_GZ_LEN = %d;" % len(gzb),
             "static const char WEB_PAGE_ETAG[] PROGMEM = \"\\\"%s\\\"\";" % hashlib.sha256(gzb).hexdigest()[:16],
             "static const uint8_t WEB_PAGE_GZ[] PROGMEM = {"]
    for i in range(0, len(gzb), 20):
        lines.append("  " + ",".join("0x%02x" % b for b in gzb[i:i + 20]) + ",")
    lines.append("};")
    path.parent.mkdir(parents=True, exist_ok=True)
    text = "\n".join(lines) + "\n"
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=str(ROOT / "web/dist"), help="directory for index.html(.gz)")
    ap.add_argument("--header", help="also write the page as a C header here")
    ap.add_argument("--langs", help="comma-separated language codes to keep (default: all)")
    ap.add_argument("--quick", action="store_true", help="leave zopfli out: the same page, gzipped faster and larger")
    ap.add_argument("--strict", action="store_true", help="fail without terser or zopfli")
    a = ap.parse_args()
    raw, gzb = build(a.langs.split(",") if a.langs else None, a.quick, a.strict)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "index.html").write_bytes(raw)
    (out / "index.html.gz").write_bytes(gzb)
    if a.header:
        write_header(Path(a.header), gzb)
    print("build_web: %d bytes, %d gzipped (budget %d)" % (len(raw), len(gzb), BUDGET))


if __name__ == "__main__":
    main()
