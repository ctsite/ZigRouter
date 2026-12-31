#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the project's website: a folder for any https host.

  python3 tools/build_site.py [--out DIR] [--serve [PORT]]
  python3 tools/build_site.py --no-installer     without a release, for tests
  python3 tools/build_site.py --from DIR         with a candidate of tools/release.py
  python3 tools/build_site.py --og               draw the link previews again

One page for each language of i18n/languages.json, from the texts in
i18n/site/ and the style and script in site/; the default language at the top,
the others in folders of their own. Beside them:

  privacy/    what the router and this website send, in each language's folder
  install/    the installer, as tools/build_installer.py makes it
  demo/       the router's own page (web/), answered by site/demo.js

In the texts {ui:KEY} is a word of the router's own page (i18n/ui/), so the two
can't drift apart, and \\n in the headline is where it breaks.

--og needs Chrome, and its pictures (site/og/) are committed; draw them again
after changing the headline or the house.
"""
import argparse
import functools
import hashlib
import html
import http.server
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
import build_installer  # noqa: E402
import build_web  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "site"
BASE = "https://zigrouter.ctsite.cc/"
REPO = "https://github.com/ctsite/ZigRouter"
# Google Analytics' ID of this website, which is public. Without one there is no
# question, no script and nothing about it on the privacy page.
GA_ID = "G-SV6VNQ9VBB"
MARK = "zigrouter-site"  # in every page, to know a folder made here
CHROME = os.environ.get("CHROME", "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome")
BOBA, PAYPAL = "https://tasict.bobaboba.me", "https://paypal.me/tasict"
esc = html.escape

# The repository's link in the header: GitHub's mark, the name, and below it the
# release with the stars and forks, which site.js asks GitHub for.
GH_MARK = ('<svg class="gh-mark" viewBox="0 0 24 24" width="26" height="26" aria-hidden="true" fill="currentColor">'
           '<path d="M10.226 17.284c-2.965-.36-5.054-2.493-5.054-5.256 0-1.123.404-2.336 1.078-3.144-.292-.741-.247'
           '-2.314.09-2.965.898-.112 2.111.36 2.83 1.01.853-.269 1.752-.404 2.853-.404 1.1 0 1.999.135 2.807.382.696'
           '-.629 1.932-1.1 2.83-.988.315.606.36 2.179.067 2.942.72.854 1.101 2 1.101 3.167 0 2.763-2.089 4.852-5.098 '
           '5.234.763.494 1.28 1.572 1.28 2.807v2.336c0 .674.561 1.056 1.235.786 4.066-1.55 7.255-5.615 7.255-10.646'
           'C23.5 6.188 18.334 1 11.978 1 5.62 1 .5 6.188.5 12.545c0 4.986 3.167 9.12 7.435 10.669.606.225 1.19-.18 '
           '1.19-.786V20.63a2.9 2.9 0 0 1-1.078.224c-1.483 0-2.359-.808-2.987-2.313-.247-.607-.517-.966-1.034-1.033'
           '-.27-.023-.359-.135-.359-.27 0-.27.45-.471.898-.471.652 0 1.213.404 1.797 1.235.45.651.921.943 1.483.943'
           '.561 0 .92-.202 1.437-.719.382-.381.674-.718.944-.943"/></svg>')
_FACT = ('<svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true" fill="none" stroke="currentColor" '
         'stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round">%s</svg>')
GH_TAG = _FACT % '<path d="M1.75 2.75v4.5l7 7 5.5-5.5-7-7h-4.5a1 1 0 0 0-1 1z"/><circle cx="5" cy="5" r=".9"/>'
GH_STAR = _FACT % '<path d="M8 1.75l1.93 3.9 4.32.63-3.13 3.05.74 4.3L8 11.6l-3.86 2.03.74-4.3L1.75 6.28l4.32-.63z"/>'
GH_FORK = _FACT % ('<circle cx="4.25" cy="3.25" r="1.5"/><circle cx="11.75" cy="3.25" r="1.5"/>'
                   '<circle cx="8" cy="12.75" r="1.5"/><path d="M4.25 4.75v.75c0 1.4 1 2.25 2.5 2.25h2.5c1.5 0 '
                   '2.5-.85 2.5-2.25v-.75M8 7.75v3.5"/>')


def repo_link(t, version):
    facts = ['<span class="gh-fact">%s%s</span>' % (GH_TAG, esc(version))] if version else []
    facts += ['<span class="gh-fact" data-gh-%s hidden>%s<span></span></span>' % (k, icon) for k, icon in (("stars", GH_STAR), ("forks", GH_FORK))]
    name = REPO.split("github.com/")[1]
    return '<a class="gh" href="%s" aria-label="%s" title="%s" data-gh="%s">%s<span class="gh-text"><span class="gh-name">%s</span><span class="gh-facts">%s</span></span></a>' % (
        REPO, esc(t["nav.repo"]), esc(t["nav.repo"]), name, GH_MARK, name, "".join(facts))


def fail(text):
    sys.exit("build_site: " + text)


# ---------- the house ----------
# A house cut open. What reaches what follows from the distance, with more for
# every floor and wall between, so the drawing and its counts agree.
W, H = 600, 520
FLOORS = [(360, 484), (240, 360), (120, 240)]  # ground floor first: ceiling and floor
WALLS = [[290], [215, 350], []]                # inner walls of each floor
COORD = (200, 455)
OUTLETS = {"kitchen": (400, 455), "landing": (318, 333), "attic": (402, 213)}
STATES = ["none"] + list(OUTLETS)
# name: (x, y, icon)
DEVICES = {"lamp": (112, 393, "bulb"), "door": (82, 452, "door"), "sensor": (330, 452, "drop"), "kitchen": (440, 385, "bulb"), "bed": (130, 268, "bulb"),
           "motion": (282, 272, "motion"), "desk": (430, 268, "bulb"), "button": (492, 330, "button"), "window": (292, 170, "door")}
ROOMS = [("60,362 288,362 288,482 60,482", ["lamp", "door"]), ("292,362 540,362 540,482 292,482", ["sensor", "kitchen"]),
         ("60,242 213,242 213,358 60,358", ["bed"]), ("217,242 348,242 348,358 217,358", ["motion"]), ("352,242 540,242 540,358 352,358", ["desk", "button"]),
         ("78,238 300,86 522,238", ["window"])]
RANGE = 255
ICONS = {"bulb": "M-3.4 3.6a6 6 0 1 1 6.8 0V5.4h-6.8zM-2.4 8.2h4.8", "door": "M-4.5 7V-7H4.5V7M-6.5 7h13M1.8 0h.01", "drop": "M0-7C3-3 5-.6 5 2.2a5 5 0 0 1-10 0C-5-.6-3-3 0-7z",
         "motion": "M0 6.5v-5M-4 -1.5a5.6 5.6 0 0 1 8 0M-6.6-4.4a9.4 9.4 0 0 1 13.2 0", "button": "M-6-6H6V6H-6zM0-1.6a1.6 1.6 0 1 0 0 3.2 1.6 1.6 0 0 0 0-3.2z"}


def level(p):
    return next(i for i, (top, floor) in enumerate(FLOORS) if top <= p[1] <= floor)


def far(a, b):
    """How far apart two things are for a signal."""
    la, lb = level(a), level(b)
    walls = sum(min(a[0], b[0]) < x < max(a[0], b[0]) for x in WALLS[la]) if la == lb else 0
    return math.dist(a, b) + 60 * abs(la - lb) + 20 * walls


def links(state):
    """Who talks to whom: (from, to, distance), and whether the router is on."""
    hubs, out = [COORD], []
    if state != "none":
        d = far(COORD, OUTLETS[state])
        if d <= RANGE:
            hubs.append(OUTLETS[state])
            out.append((OUTLETS[state], COORD, d, "hop"))
    for name, (x, y, _) in DEVICES.items():
        d, hub = min((far((x, y), h), h) for h in hubs)
        if d <= RANGE:
            out.append(((x, y), hub, d, name))
    return out


def reached(state):
    return {l[3] for l in links(state)} - {"hop"}


def house(alt, coord):
    """The drawing with the links of every state; the style shows one."""
    on = {s: reached(s) for s in STATES}
    cls = lambda ok: " ".join("on-" + s for s in STATES if ok(s))
    svg = ['<svg class="house" viewBox="0 0 %d %d" role="img" aria-label="%s">' % (W, H, esc(alt))]
    svg.append('<path class="ground" d="M0 484h%d"/>' % W)
    svg.append('<path class="roof" d="M26 250 300 62 574 250M452 166V96h36v95"/>')
    for points, who in ROOMS:
        svg.append('<polygon class="room %s" points="%s"/>' % (cls(lambda s: set(who) <= on[s]), points))
    svg.append('<path class="walls" d="M58 230V484H542V230M58 360H542M58 240H542M290 360v82M215 240v72M350 240v72"/>')
    for s in STATES:
        svg.append('<g class="links at-%s">' % s)
        for (x1, y1), (x2, y2), d, name in links(s):
            r1, r2, n = 15 if name != "hop" else 24, 20, math.dist((x1, y1), (x2, y2))
            ux, uy = (x2 - x1) / n, (y2 - y1) / n
            svg.append('<path class="%s" d="M%.0f %.0fL%.0f %.0f"/>' % ("hop" if name == "hop" else "near" if d < 130 else "mid" if d < 200 else "thin",
                                                                       x1 + ux * r1, y1 + uy * r1, x2 - ux * r2, y2 - uy * r2))
        svg.append("</g>")
    for name, (x, y, icon) in DEVICES.items():
        svg.append('<g class="dev %s" transform="translate(%d %d)"><circle r="13"/><path d="%s"/></g>' % (cls(lambda s: name in on[s]), x, y, ICONS[icon]))
    svg.append('<g class="coord" transform="translate(%d %d)"><circle r="17"/><path d="M0-3.4A3.4 3.4 0 1 0 0 3.4 3.4 3.4 0 0 0 0-3.4zM0-3.4V-9M-2.9 1.7-7.8 4.5M2.9 1.7 7.8 4.5"/><text y="51">%s</text></g>' % (*COORD, esc(coord)))
    for s, (x, y) in OUTLETS.items():
        svg.append('<g class="outlet" data-at="%s" transform="translate(%d %d)"><circle class="hit" r="30"/><rect x="-11" y="-11" width="22" height="22" rx="6"/><path d="M-3.6-3v6M3.6-3v6"/></g>' % (s, x, y))
    svg.append('<g class="box"><rect x="-19" y="-19" width="38" height="38" rx="10"/><path d="M-9 3.5H9v7H-9zM-5 7h.01M-1.5 7h.01M0 3.5V-3M-3.5-6a5 5 0 0 1 7 0M-6.6-9.2a9.4 9.4 0 0 1 13.2 0"/></g></svg>')
    return "".join(svg)


def way_round(alt, bridge):
    """Two rooms and a closed metal door, in the colours of the house: Zigbee
    stops there, Wi-Fi goes over it. The arc is drawn twice, as it has to be
    seen on the night and in the lit room."""
    arc = "M104 224C104 6 384 6 384 214"
    coord = "M0-3.4A3.4 3.4 0 1 0 0 3.4 3.4 3.4 0 0 0 0-3.4zM0-3.4V-9M-2.9 1.7-7.8 4.5M2.9 1.7 7.8 4.5"
    box = "M-9 3.5H9v7H-9zM-5 7h.01M-1.5 7h.01M0 3.5V-3M-3.5-6a5 5 0 0 1 7 0M-6.6-9.2a9.4 9.4 0 0 1 13.2 0"
    return "".join((
        '<svg class="way" viewBox="0 0 560 330" role="img" aria-label="%s">' % esc(alt),
        '<defs><clipPath id="lit"><rect x="298" y="104" width="232" height="190"/></clipPath></defs>',
        '<rect class="room" x="30" y="104" width="232" height="190"/><rect class="room on" x="298" y="104" width="232" height="190"/>',
        '<path class="walls" d="M30 294V104H530V294M262 104v62M298 104v62"/><path class="ground" d="M10 294H550"/>',
        '<rect class="gate" x="266" y="166" width="28" height="128" rx="2"/><path class="slats" d="M271 184h18M271 202h18M271 220h18M271 238h18M271 256h18M271 274h18"/>',
        '<path class="zigbee" d="M130 236 238 212"/><path class="stop" d="M243 201l16 16M259 201l-16 16"/>',
        '<path class="arc" d="%s"/><path class="arc in-lit" clip-path="url(#lit)" d="%s"/>' % (arc, arc),
        '<path class="hop" d="M407 228 452 186"/>',
        '<text class="air" x="244" y="44">Wi-Fi</text><text x="186" y="196">Zigbee</text><text class="dark" x="466" y="232">Zigbee</text>',
        '<g class="coord" transform="translate(104 242)"><circle r="20"/><path transform="scale(1.2)" d="%s"/><text y="42">%s</text></g>' % (coord, esc(bridge)),
        '<g class="unit" transform="translate(384 240)"><rect x="-22" y="-22" width="44" height="44" rx="11"/><path transform="scale(1.15)" d="%s"/></g>' % box,
        '<text class="dark" x="384" y="284">ZigRouter</text>',
        '<g class="bulb" transform="translate(470 168)"><circle r="21"/><path transform="scale(1.5)" d="%s"/></g></svg>' % ICONS["bulb"]))


# ---------- the pages ----------
def words(langs, texts):
    """The texts with the words of the router's page filled in."""
    ui = build_web.load_i18n(None)[3]

    def fill(code, s):
        def word(m):
            return ui[code].get(m.group(1)) or fail("%s: the router's page has no text %s" % (code, m.group(1)))
        return re.sub(r"\{ui:([\w.]+)\}", word, s)
    return {l["code"]: {k: fill(l["code"], v) for k, v in texts[l["code"]].items()} for l in langs}


def stamp(files, name):
    """An address that changes with the file, so nobody pairs new with old."""
    return "assets/%s?v=%s" % (name, hashlib.sha256(files["assets/" + name]).hexdigest()[:10])


def choice(t, hidden=""):
    """The button that asks about analytics again; analytics.js shows it."""
    return '<button type="button" class="again" data-consent-reset%s>%s</button>' % (hidden, esc(t["foot.ga"]))


def frame(lang, langs, t, files, version, name, title, desc, main):
    """A page's head, header and footer. name is its folder in each language's."""
    up = "../" * (lang["site"]["dir"] + name).count("/")
    home = "../" if name else ""
    T = lambda k: esc(t[k])
    link = lambda url, text: '<a href="%s">%s</a>' % (url, text)
    others = "".join('<a href="%s" lang="%s" hreflang="%s" data-lang="%s"%s>%s</a>' % (
        (up + l["site"]["dir"] + name) or "./", l["html"], l["site"]["hreflang"], l["code"], ' aria-current="page"' if l is lang else "", esc(l["name"])) for l in langs)
    url = BASE + lang["site"]["dir"] + name
    head = ['<link rel="canonical" href="%s">' % url]
    head += ['<link rel="alternate" hreflang="%s" href="%s">' % (l["site"]["hreflang"], BASE + l["site"]["dir"] + name) for l in langs]
    head.append('<link rel="alternate" hreflang="x-default" href="%s">' % (BASE + name))
    picture = BASE + stamp(files, "og-%s.png" % lang["code"])
    head += ['<meta property="og:%s" content="%s">' % (k, esc(v)) for k, v in (("type", "website"), ("site_name", "ZigRouter"), ("url", url), ("title", title),
             ("description", desc), ("image", picture), ("image:width", "1200"), ("image:height", "630"), ("locale", lang["site"]["og"]))]
    head.append('<meta name="twitter:card" content="summary_large_image">')
    if not lang["site"]["dir"] and not name:  # the first visit goes to the visitor's language
        rules = [[m, l["code"], l["site"]["dir"]] for l in langs for m in l["match"]]
        head.append("<script>(function(){try{if(localStorage.getItem('zigrouter-install-language'))return;var t=(navigator.languages&&navigator.languages[0]||navigator.language||'').toLowerCase(),r=%s;"
                    "for(var i=0;i<r.length;i++)if(t===r[i][0]||t.indexOf(r[i][0]+'-')===0){location.replace(r[i][2]+location.hash);return}}catch(e){}})()</script>" % json.dumps(rules, separators=(",", ":")))
    foot = [link(REPO, T("foot.src")), link(REPO + "/blob/main/LICENSE", T("foot.lic")), link(REPO + "/tree/main/zigbee2mqtt", T("foot.z2m")), link(REPO + "/issues", T("foot.bug")),
            link("./" if name else "privacy/", T("foot.pv"))]
    bar = scripts = ""
    if GA_ID:
        foot.append(choice(t, " hidden"))
        # In a template, so that search engines and link previews never see it.
        bar = """<template id="consent-bar"><div class="consent" role="region" aria-label="%s" data-nosnippet>
<p>%s <a href="%s#website">%s</a></p>
<div><button type="button" class="b plain" data-consent="denied">%s</button><button type="button" class="b plain" data-consent="granted">%s</button></div>
</div></template>
""" % (T("ga.label"), T("ga.text"), "" if name else "privacy/", T("foot.pv"), T("ga.no"), T("ga.yes"))
        scripts = '<script src="%s%s" data-id="%s" data-host="%s" data-lang="%s" data-page="%s"></script>\n' % (
            up, stamp(files, "analytics.js"), GA_ID, BASE.split("/")[2], lang["html"], name.strip("/") or "home")
    return """<!DOCTYPE html>
<html lang="%(html)s" class="%(code)s">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="generator" content="%(mark)s">
<meta name="color-scheme" content="light dark">
<meta name="theme-color" content="#00382D">
<title>%(title)s</title>
<meta name="description" content="%(desc)s">
%(head)s
<link rel="icon" type="image/svg+xml" href="%(up)s%(icon)s">
<link rel="stylesheet" href="%(up)s%(css)s">
</head>
<body style="--font:%(font)s">
<a class="skip" href="#main">%(skip)s</a>
<header class="top"><div class="in">
<a class="name" href="%(home)s"><img src="%(up)s%(icon)s" alt="" width="30" height="30">ZigRouter</a>
<nav><a href="%(there)s#fit">%(n_fit)s</a><a href="%(there)s#try">%(n_try)s</a><a href="%(up)sinstall/">%(n_ins)s</a></nav>
<nav class="langs" aria-label="%(n_lang)s">%(others)s</nav>
%(gh)s
</div></header>
<main id="main">
%(main)s
<section id="support" class="tint"><div class="in give"><div><h2>%(give_h)s</h2><p>%(give_p)s</p></div>
<div><p class="go"><a class="b" href="%(boba)s"><img src="%(up)s%(cup)s" alt="" width="26" height="26">%(give_boba)s</a><a class="pay" href="%(paypal)s">%(give_pay)s</a></p>
<p class="fine">%(give_note)s</p></div></div></section>
</main>
<footer><div class="in"><p class="lk">%(foot)s</p><p>%(foot_tm)s</p></div></footer>
%(bar)s%(scripts)s<script src="%(up)s%(js)s"></script>
</body>
</html>
""" % {
        "html": lang["html"], "code": lang["code"], "mark": MARK, "title": esc(title), "desc": esc(desc), "head": "\n".join(head), "up": up, "gh": repo_link(t, version),
        "give_h": T("give.h"), "give_p": T("give.p"), "give_boba": T("give.boba"), "give_pay": T("give.pay"), "give_note": T("give.note"),
        "boba": BOBA, "paypal": PAYPAL, "cup": stamp(files, "boba.png"),
        "icon": stamp(files, "icon.svg"), "css": stamp(files, "site.css"), "js": stamp(files, "site.js"), "font": esc(lang["font"]), "skip": T("skip"),
        "home": home or "./", "there": home, "n_fit": T("nav.fit"), "n_try": T("nav.try"), "n_ins": T("nav.install"), "n_lang": T("nav.lang"), "others": others,
        "main": main, "foot": "".join(foot), "foot_tm": T("foot.tm"), "bar": bar, "scripts": scripts,
    }


def privacy(lang, langs, t, files, version):
    """What the router and the website send. The question about analytics
    leads to #website."""
    def rich(k):
        s = esc(t[k].replace("{yes}", t["ga.yes"]))
        s = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", s)
        return re.sub(r"`(.+?)`", r"<code>\1</code>", s).replace("{choice}", choice(t))

    ps = lambda *keys: "".join("<p>%s</p>" % rich(k) for k in keys)
    ul = lambda *keys: "<ul>%s</ul>" % "".join("<li>%s</li>" % rich(k) for k in keys)
    ga = ps("pv.s3") + ul("pv.s4", "pv.s5", "pv.s6") + ps("pv.s7") + '<p><a href="https://policies.google.com/technologies/partner-sites">%s</a></p>' % esc(t["pv.google"])
    main = """<div class="in doc">
<h1>%s</h1><p class="when">%s</p><p class="lead">%s</p>
<h2>%s</h2>%s
<h2 id="website">%s</h2>%s%s%s
<h2>%s</h2>%s<p><a href="%s/issues">%s</a></p>
</div>""" % (esc(t["pv.h1"]), esc(t["pv.date"]), esc(t["pv.lead"]), esc(t["pv.rh"]), ps("pv.r1", "pv.r2", "pv.r3"),
             esc(t["pv.sh"]), ps("pv.s0", "pv.s1", "pv.s9", "pv.s2"), ga if GA_ID else "", ps("pv.s8"), esc(t["pv.eh"]), ps("pv.e"), REPO, esc(t["foot.bug"]))
    return frame(lang, langs, t, files, version, "privacy/", t["pv.title"], t["pv.desc"], main)


def page(lang, langs, t, files, version):
    up = "../" * lang["site"]["dir"].count("/")
    T = lambda k, **v: esc(t[k].format(**v) if v else t[k])
    items = lambda tag, cls, keys, more=lambda k: "": "<%s class=\"%s\">%s</%s>" % (
        tag, cls, "".join("<li><h3>%s</h3>%s<p>%s</p></li>" % (T(k), more(k), T(k + "p")) for k in keys), tag)
    whole = lambda s: s.replace("Wi-Fi", '<span class="nb">Wi-Fi</span>')  # no line ends at its hyphen
    n = len(DEVICES)
    radios = "".join('<input type="radio" name="at" id="at-%s" value="%s"%s>' % (s, s, " checked" if s == "landing" else "") for s in STATES)
    labels = "".join('<label for="at-%s">%s</label>' % (s, T("at." + s)) for s in STATES)
    says = "".join('<span class="at-%s">%s</span>' % (s, T("say." + s, n=len(reached(s)), all=n)) for s in STATES)
    nami = '<a href="%s">NamiBridge32</a>' % build_installer.sister("NamiBridge32", lang)  # the firmware for the ZBBridge Pro
    fit = "".join('<li class="%s"><h3>%s</h3><p class="v">%s</p><p>%s</p></li>' % (c, T("fit.%d" % i), T("fit.%dv" % i).replace("{nami}", nami), T("fit.%dp" % i).replace("{nami}", nami)) for i, c in ((1, "yes"), (2, "yes"), (3, "no"), (4, "no")))
    # The author's other projects come last, once everything about this one is said.
    family = "".join('<li><p class="who"><img src="%s%s" alt="" width="44" height="44" loading="lazy">%s</p><h3>%s</h3><p>%s</p><p class="needs">%s</p><p><a href="%s">%s</a></p></li>' % (
        up, stamp(files, icon), name, T("fam.%d" % i), T("fam.%dp" % i), T("fam.%dn" % i), build_installer.sister(name, lang), T("fam.%dg" % i))
        for i, (name, icon) in enumerate((("KazeBridge32", "kazebridge.svg"), ("NamiBridge32", "namibridge.svg")), 1))
    return frame(lang, langs, t, files, version, "", t["title"], t["desc"], """<section class="hero"><div class="in">
<div class="say"><h1>%(h1)s</h1><p class="lead">%(lead)s</p>
<p class="go"><a class="b" href="%(up)sinstall/">%(go_ins)s</a><a class="b plain" href="#try">%(go_try)s</a></p></div>
<fieldset class="place"><legend>%(house_q)s</legend>%(radios)s
<div class="picks">%(labels)s</div>
%(house)s
<p class="says" role="status">%(says)s</p><p class="note">%(house_note)s</p></fieldset>
</div></section>
<section id="fit"><div class="in"><h2>%(fit_h)s</h2><p class="lead">%(fit_p)s</p>
<ul class="fit">%(fit)s</ul><p>%(fit_net)s</p></div></section>
<section id="try" class="tint"><div class="in two">
<div><h2>%(try_h)s</h2><p class="lead">%(try_p)s</p>%(tries)s
<p class="more"><button type="button" id="again">%(try_again)s</button><a href="%(up)sdemo/?l=%(code)s" target="_blank" rel="noopener">%(try_open)s</a></p></div>
<div class="phone"><iframe id="demo" src="%(up)sdemo/?l=%(code)s" title="%(try_frame)s" loading="lazy"></iframe></div>
</div></section>
<section id="path"><div class="in"><div class="beside"><div><h2>%(path_h)s</h2><p class="lead">%(path_p)s</p></div>
%(way)s</div>%(paths)s<p class="needs">%(path_need)s</p></div></section>
<section id="more" class="tint"><div class="in"><h2>%(feat_h)s</h2>%(feats)s</div></section>
<section id="install"><div class="in"><h2>%(ins_h)s</h2><p class="lead">%(ins_p)s</p>%(steps)s
<p class="go"><a class="b" href="%(up)sinstall/">%(ins_go)s</a><a class="b plain" href="%(repo)s/releases">%(ins_files)s</a></p></div></section>
<section id="updates" class="tint"><div class="in"><h2>%(up_h)s</h2><p class="lead">%(up_p)s</p>%(ups)s</div></section>
<section id="family"><div class="in"><h2>%(fam_h)s</h2><p class="lead">%(fam_p)s</p>
<ul class="feats pairs family">%(family)s</ul></div></section>""" % {
        "code": lang["code"], "up": up, "repo": REPO,
        "h1": T("h1").replace("\n", "<br>"), "lead": T("lead"), "go_ins": T("go.install"), "go_try": T("go.try"),
        "house_q": T("house.q"), "radios": radios, "labels": labels, "house": house(t["house.alt"], t["house.coord"]), "says": says, "house_note": T("house.note"),
        "fit_h": T("fit.h"), "fit_p": T("fit.p"), "fit": fit, "fit_net": T("fit.net"),
        "try_h": T("try.h"), "try_p": T("try.p"), "tries": items("ul", "tries", ["try.%d" % i for i in range(1, 5)]), "try_again": T("try.again"), "try_open": T("try.open"), "try_frame": T("try.frame"),
        "path_h": whole(T("path.h")), "path_p": whole(T("path.p")), "way": way_round(t["path.alt"], t["path.bridge"]),
        "paths": whole(items("ul", "feats", ["path.%d" % i for i in range(1, 4)])), "path_need": whole(T("path.need")).replace("{nami}", nami),
        "feat_h": T("feat.h"), "feats": items("ul", "feats", ["feat.%d" % i for i in range(1, 7)]),
        "ins_h": T("ins.h"), "ins_p": T("ins.p"), "steps": items("ol", "steps", ["ins.%d" % i for i in range(1, 4)]), "ins_go": T("ins.go"),
        "ins_files": T("ins.files") + (" (%s)" % version if version else ""),
        "up_h": T("up.h"), "up_p": T("up.p"), "ups": items("ul", "feats pairs", ["up.%d" % i for i in range(1, 5)]),
        "fam_h": T("fam.h"), "fam_p": T("fam.p"), "family": family,
    })


def demo(langs, texts, files, version, quick):
    """The router's page with a made-up router in front of its script."""
    raw, _ = build_web.build(None, quick=quick)
    facts = {"version": version or (ROOT / "version.txt").read_text().strip(),
             "langs": {l["code"]: {"net": texts[l["code"]]["demo.net"], "names": texts[l["code"]]["demo.names"].split("|")} for l in langs}}
    first = '<meta name="robots" content="noindex"><script>window.ZR_DEMO=%s</script><script src="../%s"></script>' % (
        json.dumps(facts, ensure_ascii=False).replace("</", "<\\/"), stamp(files, "demo.js"))
    text = raw.decode()
    if text.count("<title>") != 1:
        fail("web/src/index.html needs one <title>")
    return text.replace("<title>", first + "<title>").encode()


def build(out, at=None, installer=True, quick=False):
    reg, default, langs, texts = build_web.load_i18n(None, "site")
    if langs[0]["code"] != default or langs[0]["site"]["dir"]:
        fail("i18n/languages.json: the default language comes first, at the top of the site")
    texts = words(langs, texts)
    asked = set(re.findall(r'"((?:nav|go|house|at|say|fit|try|path|feat|ins|up|fam|foot|ga|pv|give|demo)\.(?!js\b)\w+|title|desc|h1|lead|skip)"', Path(__file__).read_text(encoding="utf-8")))
    asked |= {"%s.%d%s" % (a, i, b) for a, n, bs in (("fit", 4, ("", "v", "p")), ("try", 4, ("", "p")), ("path", 3, ("", "p")), ("feat", 6, ("", "p")), ("ins", 3, ("", "p")), ("up", 4, ("", "p")), ("fam", 2, ("", "p", "n", "g"))) for i in range(1, n + 1) for b in bs}
    asked |= {a + "." + s for s in STATES for a in ("at", "say")}
    if asked != set(texts[default]):
        fail("texts asked for and those there are differ: %s" % sorted(asked ^ set(texts[default])))

    if out.exists() and any(out.iterdir()):
        if not (out / "index.html").exists() or MARK.encode() not in (out / "index.html").read_bytes():
            fail("%s isn't a site made here; not replacing it" % out)
        shutil.rmtree(out)
    out.mkdir(parents=True, exist_ok=True)
    version = build_installer.build(out / "install", at, site=True) if installer else ""
    files = {"assets/" + n: (SRC / n).read_bytes() for n in ("icon.svg", "site.css", "site.js", "analytics.js", "demo.js", "boba.png", "kazebridge.svg", "namibridge.svg")}
    files.update({"assets/og-%s.png" % l["code"]: (SRC / "og" / (l["code"] + ".png")).read_bytes() for l in langs})
    for l in langs:
        files[l["site"]["dir"] + "index.html"] = page(l, langs, texts[l["code"]], files, version).encode()
        files[l["site"]["dir"] + "privacy/index.html"] = privacy(l, langs, texts[l["code"]], files, version).encode()
    files["demo/index.html"] = demo(langs, texts, files, version, quick)
    pages = [BASE + l["site"]["dir"] + n for n in ("", "privacy/") for l in langs] + [BASE + "install/"]
    files["sitemap.xml"] = ('<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n%s</urlset>\n' % "".join("<url><loc>%s</loc></url>\n" % p for p in pages)).encode()
    files["robots.txt"] = ("User-agent: *\nAllow: /\n\nSitemap: %ssitemap.xml\n" % BASE).encode()
    for name, data in files.items():
        (out / name).parent.mkdir(parents=True, exist_ok=True)
        (out / name).write_bytes(data)
    print("site%s in %s" % (" with ZigRouter " + version if version else " without the installer", out))


def draw_previews():
    """1200 by 630, as links to the site show it."""
    _, _, langs, texts = build_web.load_i18n(None, "site")
    css = (SRC / "site.css").read_text(encoding="utf-8")
    (SRC / "og").mkdir(exist_ok=True)
    for l in langs:
        t = texts[l["code"]]
        body = """<!DOCTYPE html><html lang="%s" class="%s"><meta charset="utf-8"><style>%s
body{width:1200px;height:630px;overflow:hidden}.hero{height:630px}.og{display:flex;align-items:center;gap:36px;height:630px;padding:0 24px 0 64px}
.og .say{flex:1}.og h1{font-size:%dpx;margin:26px 0 0}.og .name{display:flex;align-items:center;gap:14px;font-size:30px;font-weight:700;color:#fff}.og .place{width:590px;flex:none}.og .place>*:not(svg){display:none}</style>
<body style="--font:%s"><section class="hero"><div class="og"><div class="say"><div class="name"><img src="%s" width="48" height="48">ZigRouter</div><h1>%s</h1></div><div class="place"><input type="radio" id="at-landing" checked>%s</div></div></section>""" % (
            l["html"], l["code"], css, 52 if l["code"] == "en" else 50, esc(l["font"]), (SRC / "icon.svg").as_uri(), esc(t["h1"]).replace("\n", "<br>"), house(t["house.alt"], t["house.coord"]))
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "og.html").write_text(body, encoding="utf-8")
            subprocess.run([CHROME, "--headless", "--hide-scrollbars", "--force-device-scale-factor=1", "--window-size=1200,630", "--user-data-dir=" + tmp + "/profile",
                            "--screenshot=" + str(SRC / "og" / (l["code"] + ".png")), (Path(tmp) / "og.html").as_uri()], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
        print("site/og/%s.png" % l["code"])


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--out", type=Path, default=build_installer.BUILD / "site")
    p.add_argument("--from", type=Path, metavar="DIR", dest="at")
    p.add_argument("--no-installer", action="store_true")
    p.add_argument("--quick", action="store_true", help="the demo without zopfli")
    p.add_argument("--serve", nargs="?", type=int, const=8035, metavar="PORT")
    p.add_argument("--og", action="store_true")
    a = p.parse_args()
    if a.og:
        return draw_previews()
    build(a.out, a.at, not a.no_installer, a.quick)
    if a.serve:
        print("http://localhost:%d  (Ctrl-C ends it)" % a.serve)
        try:
            http.server.ThreadingHTTPServer(("127.0.0.1", a.serve), functools.partial(build_installer.Server, directory=str(a.out))).serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
