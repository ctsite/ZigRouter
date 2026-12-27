#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the install page: a folder for any https site.

  python3 tools/build_installer.py [--out DIR] [--from DIR] [--serve [PORT]]

It takes the newest version that is published, the one routers are offered
(update.json on the branch "updates"), so the page never hands out
a build of somebody's own. --from takes a version that isn't out yet, from
where tools/release.py leaves a candidate. The file has to be the one that list
names and to carry the project's signature. Beside it go the page (installer/, with the
texts of i18n/install/ and the device's style), the tool for the Zigbee chip,
and Espressif's esptool-js.

It needs no key, only openssl; GH_TOKEN, where there is one, only raises
GitHub's limit. tools/build_site.py puts this page into the website. --serve opens the folder to this
computer, at http://localhost:8034, where browsers allow a serial port too.
"""
import argparse
import base64
import functools
import gzip
import hashlib
import http.server
import io
import json
import os
import re
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

sys.dont_write_bytecode = True
import build_web  # noqa: E402
import sign  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "installer"
BUILD = Path(os.environ.get("ZR_INSTALLER_BUILD", str(Path.home() / "esp/build/zigrouter")))
SITE = "https://api.github.com"
FEED = "/repositories/1513557847/contents/update.json?ref=updates"  # where routers look, too
FLASH = 2 << 20  # what the bridge has, and the firmware is built for

# The author's other projects: their sites, and the languages' folders there.
SISTERS = {"KazeBridge32": ("https://kazebridge32.ctsite.cc/", ("", "zh-TW/", "ja/")),
           "NamiBridge32": ("https://namibridge32.ctsite.cc/", ("", "zh-TW/"))}

TOOL = "esptool-js-0.7.1"
TOOL_URL = "https://registry.npmjs.org/esptool-js/-/%s.tgz" % TOOL
TOOL_SHA512 = "vw1isT5ROHgpRmMG3y6B81dceeZ7O1WhF1x05qFbAlH8N0N/pOQqODzJLA+36lCbOXCw06iA4CWctyrQQ7VeSA=="


def fail(text):
    sys.exit("build_installer: " + text)


def fetch(url):
    try:
        headers = {}
        if url.startswith(SITE + "/"):
            headers["Accept"] = "application/vnd.github.raw"
            if os.environ.get("GH_TOKEN"):
                headers["Authorization"] = "Bearer " + os.environ["GH_TOKEN"]
        ask = urllib.request.Request(url, headers=headers)
        with urllib.request.urlopen(ask, timeout=60) as r:
            return r.read()
    except OSError as e:
        fail("%s: %s" % (url, e))


def sister(name, lang):
    """Another project's site, in this language where it has it, or else in English."""
    url, dirs = SISTERS[name]
    return url + (lang["site"]["dir"] if lang["site"]["dir"] in dirs else "")


def b64(data):
    return base64.b64encode(data).decode()


def firmware(at):
    """The published version, or the one in a folder: its .gz and the .bin inside."""
    m = json.loads((at / "update.json").read_bytes() if at else fetch(SITE + FEED))
    gz = (at / ("zigrouter-%s.bin.gz" % m["version"])).read_bytes() if at else fetch(SITE + m["path"])
    if len(gz) != m["size"] or hashlib.sha256(gz).hexdigest() != m["sha256"]:
        fail("the published file isn't the one update.json names")
    image = gzip.decompress(gz)
    for what, data in ((".bin.gz", gz), (".bin", image)):
        why = sign.verdict(data)
        if why:
            fail("the published %s is %s" % (what, why))
    return m["version"], gz, image


def esptool_js():
    """Its one file and its license, from the pinned archive."""
    at = BUILD / "downloads" / (TOOL + ".tgz")
    data = at.read_bytes() if at.exists() else fetch(TOOL_URL)
    if b64(hashlib.sha512(data).digest()) != TOOL_SHA512:
        fail("%s isn't the pinned one" % (at if at.exists() else TOOL_URL))
    at.parent.mkdir(parents=True, exist_ok=True)
    at.write_bytes(data)
    with tarfile.open(fileobj=io.BytesIO(data)) as z:
        return {TOOL + "/" + n: z.extractfile("package/" + n).read() for n in ("bundle.js", "LICENSE")}


def page(facts):
    """One HTML file that allows only its own script and files of its own
    site, so nothing typed here has anywhere to go."""
    _, default, langs, tables = build_web.load_i18n(None, "install")
    js = "\n".join((SRC / n).read_text(encoding="utf-8") for n in ("board.js", "install.js"))
    # Keys that are put together: a choice's second line, a step's name, an error.
    asked = set(re.findall(r"'([a-z]+\.[A-Za-z0-9]+)'", js))
    asked |= {k + "2" for k in re.findall(r"\bchoice\('[a-z]*', '([a-z.]+)'\)", js)}
    asked |= {"st." + n for n in re.findall(r"'(\w+)'", re.search(r"const WAYS = \{(.*?)\};", js).group(1))}
    asked |= {"x." + c for c in re.findall(r"fault\((?:[^()]*\? )?'(\w+)'", js) + re.findall(r"fault\([^()]*: '(\w+)'\)", js)}
    asked |= {"x." + c for c in re.findall(r"this\.why\(e, '(\w+)'\)", js)}
    asked |= {"x." + c for a in re.findall(r"this\.why\(e, found \? '(\w+)' : '(\w+)'\)", js) for c in a}
    keys = set(tables[default])
    if asked - keys or keys - asked:
        fail("texts the page asks for and there aren't: %s; texts nobody asks for: %s" % (sorted(asked - keys), sorted(keys - asked)))

    meta = [{k: l[k] for k in ("code", "label", "name", "html", "match", "font")} for l in langs]
    for m, l in zip(meta, langs):
        m["sisters"] = {n: sister(n, l) for n in SISTERS}
    short = functools.partial(json.dumps, ensure_ascii=False, separators=(",", ":"))
    script = "'use strict';\nconst INSTALL=%s,LANGS=%s,DEFLANG=%s,STR=%s;\n%s" % (
        short(facts), short(meta), short(default), short(tables), build_web.minify(js))
    device = (ROOT / "web/src/index.html").read_text(encoding="utf-8")
    policy = "; ".join(["default-src 'none'", "script-src 'self' 'sha256-%s'" % b64(hashlib.sha256(script.encode()).digest()),
                        "style-src 'unsafe-inline'", "img-src data:", "connect-src 'self'", "base-uri 'none'", "form-action 'none'"])
    css = "\n".join(build_web.minify(p.read_text(encoding="utf-8")) for p in (ROOT / "web/src/style.css", SRC / "style.css"))
    html = (SRC / "index.html").read_text(encoding="utf-8")
    for mark, text in (("@LANG@", next(l["html"] for l in langs if l["code"] == default)), ("@POLICY@", policy),
                       ("@ICON@", re.search(r'<link rel="icon"[^>]* href="([^"]+)"', device).group(1)), ("/*@CSS@*/", css), ("/*@JS@*/", script)):
        if html.count(mark) != 1:
            fail("installer/index.html needs %s once" % mark)
        html = html.replace(mark, text)
    return html.encode()


def build(out, at=None, site=False):
    version, gz, image = firmware(at)
    names = {"gz": ("zigrouter-%s.bin.gz" % version, gz), "bin": ("zigrouter-%s.bin" % version, image)}
    facts = {k: {"file": n, "size": len(d), "sha256": hashlib.sha256(d).hexdigest()} for k, (n, d) in names.items()}
    files = {"index.html": page({"version": version, "tool": "./%s/bundle.js" % TOOL, "flash": FLASH, "site": site, **facts})}
    files.update({"firmware/" + n: d for n, d in names.values()})
    files.update(esptool_js())
    files["efr32_xmodem.py"] = (ROOT / "tools/efr32_xmodem.py").read_bytes()
    if out.exists() and any(out.iterdir()):
        if not (out / "index.html").exists() or b"const INSTALL=" not in (out / "index.html").read_bytes():
            fail("%s isn't an install page; not replacing it" % out)
        shutil.rmtree(out)
    for name, data in files.items():
        (out / name).parent.mkdir(parents=True, exist_ok=True)
        (out / name).write_bytes(data)
    print("ZigRouter %s in %s" % (version, out))
    for name, data in files.items():
        print("  %s  %7d  %s" % (hashlib.sha256(data).hexdigest()[:16], len(data), name))
    return version


class Server(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, *args):
        pass


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--out", type=Path, default=BUILD / "installer")
    p.add_argument("--from", type=Path, metavar="DIR", dest="at")
    p.add_argument("--serve", nargs="?", type=int, const=8034, metavar="PORT")
    a = p.parse_args()
    build(a.out, a.at)
    if a.serve:
        print("http://localhost:%d  (Ctrl-C ends it)" % a.serve)
        try:
            http.server.ThreadingHTTPServer(("127.0.0.1", a.serve), functools.partial(Server, directory=str(a.out))).serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
