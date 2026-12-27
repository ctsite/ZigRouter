// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_signature.h"

#include <Arduino.h>
#include <string.h>

#include "signing_key.h"
#include "zr_log.h"

static const uint8_t MARK[4] = {'Z', 'R', SignatureCheck::LENGTH & 0xFF, SignatureCheck::LENGTH >> 8};

void SignatureCheck::feed(const uint8_t *p, size_t n) {
  // In the extra field of a .gz's header, or behind a plain image's boot loader.
  if (!at && n) place = p[0] == 0x1F ? 12 : 0x1000 - sizeof(found);
  while (n) {
    size_t take = n;
    if (at < place) {
      take = min(n, place - at);
      hash.add(p, take);
    } else if (at < place + sizeof(found)) {
      take = min(n, place + sizeof(found) - at);
      memcpy(found + (at - place), p, take);
    } else {
      hash.add(p, take);
    }
    at += take;
    p += take;
    n -= take;
  }
}

const char *SignatureCheck::verdict() {
  if (!at || at < place + sizeof(found) || memcmp(found, MARK, sizeof(MARK))) return "unsigned";
  // The core stops the firmware when it doesn't get the 6 KB of stack this takes.
  if (ESP.getMaxFreeBlockSize() < 10000) return "no_memory";
  uint32_t t0 = millis();
  hash.end();
  BearSSL::PublicKey key(SIGNING_KEY);
  BearSSL::SigningVerifier verifier(&key);
  bool ours = verifier.verify(&hash, found + sizeof(MARK), LENGTH);
  zlog("ota", "signature %s, checked in %u ms with %u bytes free", ours ? "fits" : "doesn't fit", (unsigned)(millis() - t0),
       (unsigned)ESP.getFreeHeap());
  return ours ? "" : "bad_signature";
}
