// SPDX-License-Identifier: GPL-3.0-or-later
// Tells whether the project signed a firmware file, while the file goes by.
// tools/sign.py makes the signature and says where it is. It covers the whole
// file but itself.
#pragma once
#include <BearSSLHelpers.h>
#include <stddef.h>
#include <stdint.h>

class SignatureCheck {
 public:
  static const size_t LENGTH = 384;  // RSA-3072

  SignatureCheck() { hash.begin(); }
  void feed(const uint8_t *p, size_t n);
  // Once all of it went by: "" when the project signed it, else "unsigned",
  // "bad_signature" or "no_memory".
  const char *verdict();

 private:
  BearSSL::HashSHA256 hash;
  size_t at = 0, place = 0;
  uint8_t found[4 + LENGTH];  // the mark before a signature, and the signature
};
