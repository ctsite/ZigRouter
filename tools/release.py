#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the version in version.txt, 0.7.0 or a beta like 0.7.0-beta.1.

  python3 tools/release.py             a candidate, to try on a router first;
                                       as 0.7.0-beta.0 it takes beta.1 later
  python3 tools/release.py --publish   what .github/workflows/release.yml runs

Without --publish it builds the committed tree, signs the images with the
project's key (tools/sign.py) and leaves them in build/release with the
manifest, where tools/build_installer.py --from takes them. Nothing leaves the
computer.

To release: set version.txt, write i18n/notes/<version>.json (bullets by
language, shown on the router's page before installing), commit, push, then tag
that commit with the version and push the tag. GitHub builds it and runs this
with --publish on the image (--image), in a job that has the key and none of
what was downloaded for the build.

Publishing makes the release with the files for people; a beta is marked as a
pre-release. Routers can't read those files: the server they come from doesn't
agree to TLS records small enough for an ESP8266. So the image goes onto the
branch "updates" as well, which GitHub's API hands out, and last the lists
routers read: update.json names the newest release, and beta.json the newest
version of either kind. Until that last step no router sees the version. A
second run picks up where a failed one stopped; a published file is never
replaced by another.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

sys.dont_write_bytecode = True
import sign  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
REPO = "ctsite/ZigRouter"
# Installed routers ask at this address: the repository's number, the branch
# and the names of the two lists stay as they are.
API = "https://api.github.com"
CONTENTS = "/repositories/1513557847/contents/%s?ref=updates"
BRANCH = "updates"
STABLE, BETA = "update.json", "beta.json"
BUILD = Path.home() / "esp/build/zigrouter/build"
MAX_MANIFEST = 2048  # the router takes 4096; its memory is small
VERSION = re.compile(r"(\d+)\.(\d+)\.(\d+)(?:-beta\.(0|[1-9]\d*))?")


def fail(text):
    sys.exit("release: " + text)


def order(version):
    """To compare by: a release comes after its betas (src/zr_version.h)."""
    m = VERSION.fullmatch(version) or fail("%r isn't a version like 0.7.0 or 0.7.0-beta.1" % version)
    return tuple(int(x) for x in m.groups()[:3]) + (int(m[4]) if m[4] else 1 << 30,)


def run(*args, data=None, env=None):
    r = subprocess.run(args, cwd=ROOT, input=data, capture_output=True, env={**os.environ, **(env or {})})
    if r.returncode:
        fail("%s: %s" % (" ".join(args[:3]), r.stderr.decode(errors="replace").strip()))
    return r.stdout


def git(*args, **more):
    return run("git", *args, **more).decode().strip()


def published(name):
    """What a router gets for this file, or None when there is no such thing.
    Signed in only for the limit: without it GitHub answers 60 times an hour
    for each address, and its own machines share theirs."""
    headers = {"Accept": "application/vnd.github.raw", "User-Agent": "ZigRouter"}
    if os.environ.get("GH_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GH_TOKEN"]
    try:
        with urllib.request.urlopen(urllib.request.Request(API + CONTENTS % name, headers=headers), timeout=60) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        fail("%s answered %d for %s%s" % (API, e.code, name, "; its limit is 60 requests an hour" if e.code in (403, 429) else ""))


def put(name, data, message, replace=False):
    """Commits a file to the branch, without touching the working tree, and
    waits until routers get it: GitHub may hand out the old one for a minute."""
    there = git("ls-remote", "origin", "refs/heads/" + BRANCH).split()
    parent = there[0] if there else None
    if parent:
        git("fetch", "-q", "--depth=1", "origin", BRANCH)
    blob = git("hash-object", "-w", "--stdin", data=data)
    old = git("ls-tree", parent, name).split() if parent else []
    if old and old[2] != blob and not replace:
        fail("%s was published with other contents; raise version.txt instead" % name)
    if not old or old[2] != blob:
        with tempfile.TemporaryDirectory() as tmp:
            index = {"GIT_INDEX_FILE": str(Path(tmp) / "index")}
            if parent:
                git("read-tree", parent, env=index)
            git("update-index", "--add", "--cacheinfo", "100644,%s,%s" % (blob, name), env=index)
            tree = git("write-tree", env=index)
        commit = git("commit-tree", tree, *(["-p", parent] if parent else []), "-m", message)
        git("push", "-q", "origin", "%s:refs/heads/%s" % (commit, BRANCH))
    until = time.monotonic() + 180
    while published(name) != data:
        if time.monotonic() > until:
            fail("%s doesn't arrive intact" % name)
        time.sleep(10)
    print("  %s is on the branch %s" % (name, BRANCH))


def offer(name, manifest, version):
    """Names this version in a list, unless a newer one stands there."""
    now = published(name)
    if now and order(json.loads(now)["version"]) > order(version):
        return print("  %s keeps %s" % (name, json.loads(now)["version"]))
    put(name, manifest, "Offer %s in %s" % (version, name), replace=True)


def release(version, files, sums, notes):
    """The release for people, with every file."""
    files = {**files, "SHA256SUMS": sums.encode()}
    r = subprocess.run(["gh", "release", "view", version, "--repo", REPO, "--json", "assets"], capture_output=True, text=True)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for n, d in files.items():
            (tmp / n).write_bytes(d)
        if r.returncode:
            if "not found" not in r.stderr:
                fail("gh release view: " + r.stderr.strip())
            kind = ["--prerelease", "--latest=false"] if "-" in version else []
            run("gh", "release", "create", version, "--repo", REPO, "--verify-tag", "--title", version, *kind, "--notes-file", "-",
                *(str(tmp / n) for n in files), data=("\n".join("- " + x for x in notes["en"]) + "\n").encode())
            return print("  release created")
        there = {a["name"] for a in json.loads(r.stdout)["assets"]}
        for n, d in files.items():
            if n not in there:
                run("gh", "release", "upload", version, str(tmp / n), "--repo", REPO)
                print("  %s uploaded" % n)
            elif run("gh", "release", "download", version, "--repo", REPO, "--pattern", n, "--output", "-") != d:
                fail("%s was published with other contents; raise version.txt instead" % n)
    print("  release is complete")


def notes_of(version):
    path = ROOT / "i18n/notes" / (version + ".json")
    if not path.exists():
        fail("write %s first" % path.relative_to(ROOT))
    notes = json.loads(path.read_text(encoding="utf-8"))
    codes = [l["code"] for l in json.loads((ROOT / "i18n/languages.json").read_text(encoding="utf-8"))["languages"]]
    if sorted(notes) != sorted(codes) or not all(notes.values()):
        fail("%s needs bullets in %s" % (path.name, ", ".join(codes)))
    return notes


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--publish", action="store_true", help="release it, from the commit its tag is on")
    p.add_argument("--image", type=Path, metavar="FILE", help="the firmware.bin that ZR_RELEASE=1 pio run made, instead of building it")
    a = p.parse_args()

    version = (ROOT / "version.txt").read_text().strip()
    order(version)
    notes = notes_of(version)
    if git("status", "--porcelain"):
        fail("commit everything first")
    if a.publish:
        if version.endswith("-beta.0"):
            fail("beta.0 is for candidates")
        if git("rev-parse", "HEAD") != git("rev-parse", version + "^{commit}"):
            fail("the tag %s is on another commit" % version)
        if json.loads(run("gh", "repo", "view", REPO, "--json", "visibility"))["visibility"] != "PUBLIC":
            fail("%s is private, so no router could read the update" % REPO)

    # Routers take only what this key signed. Without it there is no release:
    # one signed with another key would be refused by all of them.
    key = sign.private_key()
    if not key.exists():
        fail("the signing key isn't at %s" % key)
    if sign.public_of(key) != sign.PUBLIC.read_bytes():
        fail("%s isn't the project's key, whose public half is %s" % (key, sign.PUBLIC.relative_to(ROOT)))

    if not a.image:
        own = Path.home() / ".platformio/penv/bin/pio"
        pio = str(own) if own.exists() else shutil.which("pio") or fail("PlatformIO isn't installed")
        subprocess.run([pio, "run", "-s"], cwd=ROOT, check=True, env={**os.environ, "ZR_RELEASE": "1"})
    names = ["zigrouter-%s.bin.gz" % version, "zigrouter-%s.bin" % version]
    image = sign.signed_bin((a.image or BUILD / "zbbridge/firmware.bin").read_bytes(), key)
    files = dict(zip(names, (sign.packed(image, key), image)))
    for n in names:
        if sign.verdict(files[n]):
            fail("%s: %s" % (n, sign.verdict(files[n])))
    build = git("rev-parse", "--short=7", "HEAD").encode()
    if build not in files[names[1]] or build + b"-dirty" in files[names[1]]:
        fail("the image doesn't carry build %s" % build.decode())
    if version.encode() + b"\0" not in files[names[1]]:
        fail("the image doesn't call itself %s" % version)
    for n in ("zigrouter.mjs", "zigrouter-rename.mjs"):
        files[n] = (ROOT / "zigbee2mqtt" / n).read_bytes()

    image = files[names[0]]
    manifest = json.dumps({
        "version": version, "size": len(image), "md5": hashlib.md5(image).hexdigest(),
        "sha256": hashlib.sha256(image).hexdigest(),
        "path": CONTENTS % names[0], "notes": notes,
    }, ensure_ascii=False, separators=(",", ":")).encode()
    if len(manifest) > MAX_MANIFEST:
        fail("the manifest is %d bytes, over %d; shorten the notes" % (len(manifest), MAX_MANIFEST))
    sums = "".join("%s  %s\n" % (hashlib.sha256(d).hexdigest(), n) for n, d in files.items())
    print("ZigRouter %s, commit %s, image %d bytes, manifest %d bytes" % (version, build.decode(), len(image), len(manifest)))
    print(sums, end="")
    if not a.publish:
        out = BUILD / "release"
        out.mkdir(parents=True, exist_ok=True)
        for n in names:
            (out / n).write_bytes(files[n])
        (out / STABLE).write_bytes(manifest)
        return print("in %s; nothing published" % out)

    release(version, files, sums, notes)
    put(names[0], image, "Add the image of %s" % version)
    if "-" not in version:
        offer(STABLE, manifest, version)
    offer(BETA, manifest, version)
    print("done: https://github.com/%s/releases/tag/%s" % (REPO, version))


if __name__ == "__main__":
    main()
