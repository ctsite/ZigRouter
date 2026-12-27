#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Publish the version in version.txt on GitHub and offer it to routers.

  python3 tools/release.py [--dry-run]

Builds the committed tree, signs the images with the project's key
(tools/sign.py), tags the commit <version> and makes the release with the
files. Routers can't read those: the server they come from doesn't agree to
TLS records small enough for an ESP8266. So the image goes onto the branch
"updates" as well, which GitHub's API hands out, and last the manifest routers
read, update.json. Until that last step no router sees the version. A second
run picks up where a failed one stopped; a published file is never replaced by
another.

Release notes come from i18n/notes/<version>.json: bullets by language, shown
on the router's page before installing.

This runs on the computer that has the signing key, with GitHub's command line
tool (gh) signed in. --dry-run leaves the signed files and the manifest in
build/release, where tools/build_installer.py --from takes them.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

import sign

ROOT = Path(__file__).resolve().parent.parent
REPO = "ctsite/ZigRouter"
# Installed routers ask at this address: the repository's number, the branch
# and update.json stay as they are.
API = "https://api.github.com"
CONTENTS = "/repositories/1513557847/contents/%s?ref=updates"
BRANCH = "updates"
BUILD = Path.home() / "esp/build/zigrouter/build"
MAX_MANIFEST = 2048  # the router takes 4096; its memory is small


def fail(text):
    sys.exit("release: " + text)


def run(*args, data=None, env=None):
    r = subprocess.run(args, cwd=ROOT, input=data, capture_output=True, env={**os.environ, **(env or {})})
    if r.returncode:
        fail("%s: %s" % (" ".join(args[:3]), r.stderr.decode(errors="replace").strip()))
    return r.stdout


def git(*args, **more):
    return run("git", *args, **more).decode().strip()


def published(name):
    """What a router gets for this file, or None when there is no such thing."""
    request = urllib.request.Request(API + CONTENTS % name, headers={"Accept": "application/vnd.github.raw", "User-Agent": "ZigRouter"})
    try:
        with urllib.request.urlopen(request, timeout=60) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        fail("%s answered %d for %s%s" % (API, e.code, name, "; its limit is 60 requests an hour" if e.code in (403, 429) else ""))


def put(name, data, version, replace=False):
    """Commits a file to the branch, without touching the working tree, and
    waits until routers get it: GitHub may hand out the old one for a minute."""
    there = git("ls-remote", "origin", "refs/heads/" + BRANCH).split()
    parent = there[0] if there else None
    if parent:
        git("fetch", "-q", "origin", BRANCH)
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
        commit = git("commit-tree", tree, *(["-p", parent] if parent else []), "-m",
                     "Offer %s" % version if replace else "Add the image of %s" % version)
        git("push", "-q", "origin", "%s:refs/heads/%s" % (commit, BRANCH))
    until = time.monotonic() + 180
    while published(name) != data:
        if time.monotonic() > until:
            fail("%s doesn't arrive intact without signing in" % name)
        time.sleep(15)
    print("  %s is on the branch %s" % (name, BRANCH))


def release(version, files, sums, notes):
    """The release for people, with every file."""
    r = subprocess.run(["gh", "release", "view", version, "--repo", REPO, "--json", "assets"], capture_output=True, text=True)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for n, d in files.items():
            (tmp / n).write_bytes(d)
        if r.returncode:
            if "not found" not in r.stderr:
                fail("gh release view: " + r.stderr.strip())
            text = "\n".join("- " + x for x in notes["en"]) + "\n\nSHA-256:\n\n```\n" + sums + "```\n"
            run("gh", "release", "create", version, "--repo", REPO, "--verify-tag", "--title", "ZigRouter " + version, "--notes-file", "-",
                *(str(tmp / n) for n in files), data=text.encode())
            return print("  release created")
        there = {a["name"] for a in json.loads(r.stdout)["assets"]}
        for n, d in files.items():
            if n not in there:
                run("gh", "release", "upload", version, str(tmp / n), "--repo", REPO)
                print("  %s uploaded" % n)
            elif run("gh", "release", "download", version, "--repo", REPO, "--pattern", n, "--output", "-") != d:
                fail("%s was published with other contents; raise version.txt instead" % n)
    print("  release is complete")


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--dry-run", action="store_true", help="check and build, publish nothing")
    dry = p.parse_args().dry_run

    version = (ROOT / "version.txt").read_text().strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        fail("version.txt says %r; the router compares x.y.z" % version)
    notes_path = ROOT / "i18n/notes" / (version + ".json")
    if not notes_path.exists():
        fail("write %s first" % notes_path.relative_to(ROOT))
    notes = json.loads(notes_path.read_text(encoding="utf-8"))
    codes = [l["code"] for l in json.loads((ROOT / "i18n/languages.json").read_text(encoding="utf-8"))["languages"]]
    if sorted(notes) != sorted(codes) or not all(notes.values()):
        fail("%s needs bullets in %s" % (notes_path.name, ", ".join(codes)))

    if git("status", "--porcelain"):
        fail("commit everything first")
    if not re.search(r"github\.com[:/]%s(\.git)?$" % REPO, git("remote", "get-url", "origin")):
        fail("origin isn't %s" % REPO)
    git("fetch", "-q", "--tags", "origin")
    head = git("rev-parse", "HEAD")
    if git("rev-parse", "origin/main") != head:
        fail("HEAD isn't origin/main; push first")
    tags = git("tag", "-l", version)
    if tags and git("rev-parse", version + "^{commit}") != head:
        fail("tag %s is on another commit" % version)

    # Routers take only what this key signed. Without it there is no release:
    # one signed with another key would be refused by all of them.
    key = sign.private_key()
    if not key.exists():
        fail("the signing key isn't at %s" % key)
    if sign.public_of(key) != sign.PUBLIC.read_bytes():
        fail("%s isn't the project's key, whose public half is %s" % (key, sign.PUBLIC.relative_to(ROOT)))

    pio = Path.home() / ".platformio/penv/bin/pio"
    subprocess.run([str(pio), "run", "-s"], cwd=ROOT, check=True, env={**os.environ, "ZR_RELEASE": "1"})
    names = ["zigrouter-%s.bin.gz" % version, "zigrouter-%s.bin" % version]
    image = sign.signed_bin((BUILD / "zbbridge/firmware.bin").read_bytes(), key)
    files = dict(zip(names, (sign.packed(image, key), image)))
    for n in names:
        if sign.verdict(files[n]):
            fail("%s: %s" % (n, sign.verdict(files[n])))
        (BUILD / "release" / n).write_bytes(files[n])
    build = git("rev-parse", "--short", "HEAD").encode()
    if build not in files[names[1]] or build + b"-dirty" in files[names[1]]:
        fail("the image doesn't carry build %s" % build.decode())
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
    if dry:
        (BUILD / "release/update.json").write_bytes(manifest)
        return print("dry run: nothing published")
    if json.loads(run("gh", "repo", "view", REPO, "--json", "visibility"))["visibility"] != "PUBLIC":
        fail("%s is private, so no router could read the update" % REPO)

    if not tags:
        git("tag", "-a", version, "-m", "ZigRouter %s\n\n%s" % (version, "\n".join("- " + x for x in notes["en"])))
    git("push", "-q", "origin", version)
    release(version, files, sums, notes)
    put(names[0], image, version)
    put("update.json", manifest, version, replace=True)
    print("done: https://github.com/%s/releases/tag/%s" % (REPO, version))


if __name__ == "__main__":
    main()
