#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the router logic for this computer and runs it against a made-up NCP.
# With HERDSMAN set to a zigbee-herdsman checkout and TYPESCRIPT to an installed
# typescript package, herdsman's parser reads every message sent. OpenSSL stands
# in for BearSSL (OPENSSL for one that isn't Homebrew's).
set -e
cd "$(dirname "$0")/../.."
JSON=${ARDUINOJSON:-$HOME/esp/build/zigrouter/libdeps/zbbridge/ArduinoJson/src}
SSL=${OPENSSL:-/opt/homebrew/opt/openssl}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
python3 -B test/host/signed.py "$OUT"
c++ -std=c++17 -g -fsanitize=address,undefined -Wall -include cstdarg -DZR_VERSION='"0.1.0"' -DZR_BUILD='"test"' -DZR_DATE='"20261222"' \
  -Itest/host -Isrc -I"$OUT" -I"$JSON" -I"$SSL/include" -L"$SSL/lib" test/host/main.cpp src/zr_zigbee.cpp src/zr_map.cpp src/zr_relay.cpp \
  src/zr_names_parse.cpp src/zr_tasmota.cpp src/zr_upload.cpp src/zr_signature.cpp -lcrypto -o "$OUT/host"
"$OUT/host" "$OUT" > "$OUT/log" || { cat "$OUT/log"; exit 1; }
cat "$OUT/log"
node test/host/rename.mjs
[ -z "$HERDSMAN" ] || node test/host/check.mjs "$HERDSMAN" "$TYPESCRIPT" "$OUT/log"
