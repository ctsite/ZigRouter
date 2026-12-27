# SPDX-License-Identifier: GPL-3.0-or-later
# PlatformIO post-build script: check the image against what Tasmota's
# upload and eboot need, and write the files to install next to it, unsigned.
import shutil
import sys
from pathlib import Path

Import("env")  # noqa: F821  (provided by PlatformIO)

sys.path.insert(0, env.subst("$PROJECT_DIR/tools"))  # noqa: F821
from sign import packed  # noqa: E402

MAX_RAW = 742 * 1024  # below the running Tasmota's own size, so the staged copy never overlaps


def check_and_package(source, target, env):
    bin_path = Path(str(target[0]))
    data = bin_path.read_bytes()
    problems = []
    if data[0] != 0xE9:
        problems.append("first byte is 0x%02X, not 0xE9" % data[0])
    if data[2] != 0x03:
        problems.append("flash mode byte is 0x%02X, not DOUT (0x03)" % data[2])
    size_code, freq = data[3] >> 4, data[3] & 0x0F
    if size_code != 0x3:
        problems.append("flash size code is 0x%X, not 2 MB (0x3)" % size_code)
    if freq != 0x0:
        problems.append("flash frequency code is 0x%X, not 40 MHz (0x0)" % freq)
    if len(data) > MAX_RAW:
        problems.append("image is %d bytes, over %d" % (len(data), MAX_RAW))
    if problems:
        bin_path.unlink()
        raise SystemExit("Image check failed: " + "; ".join(problems))
    root = Path(env.subst("$PROJECT_DIR"))
    version = (root / "version.txt").read_text().strip()
    out = Path(env.subst("$PROJECT_BUILD_DIR")) / "release"
    out.mkdir(parents=True, exist_ok=True)
    name = "zigrouter-%s" % version
    shutil.copyfile(bin_path, out / (name + ".bin"))
    gz_size = (out / (name + ".bin.gz")).write_bytes(packed(data))
    print("Image OK: %d bytes (%d gzipped), DOUT, 2 MB, 40 MHz -> %s" % (len(data), gz_size, out))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", check_and_package)  # noqa: F821
