// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the core's BearSSL classes that src/zr_signature.cpp uses, with
// OpenSSL behind them: a second opinion on what tools/sign.py makes.
#pragma once
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>

#include <cstdint>
#include <cstring>
namespace BearSSL {
class HashSHA256 {
 public:
  ~HashSHA256() { EVP_MD_CTX_free(c); }
  void begin() { EVP_DigestInit(c, EVP_sha256()); }
  void add(const void *p, uint32_t n) { EVP_DigestUpdate(c, p, n); }
  void end() { EVP_DigestFinal(c, out, nullptr); }
  const void *hash() { return out; }
  unsigned char out[32];

 private:
  EVP_MD_CTX *c = EVP_MD_CTX_new();
};
class PublicKey {
 public:
  PublicKey(const char *pem) {
    BIO *b = BIO_new_mem_buf(pem, -1);
    key = PEM_read_bio_PUBKEY(b, nullptr, nullptr, nullptr);
    BIO_free(b);
  }
  ~PublicKey() { EVP_PKEY_free(key); }
  EVP_PKEY *key;
};
class SigningVerifier {
 public:
  SigningVerifier(PublicKey *k) : key(k->key) {}
  bool verify(HashSHA256 *hash, const void *signature, uint32_t n) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(key, nullptr);
    bool ok = c && EVP_PKEY_verify_init(c) > 0 && EVP_PKEY_CTX_set_rsa_padding(c, RSA_PKCS1_PADDING) > 0 &&
              EVP_PKEY_CTX_set_signature_md(c, EVP_sha256()) > 0 &&
              EVP_PKEY_verify(c, (const unsigned char *)signature, n, hash->out, sizeof(hash->out)) == 1;
    EVP_PKEY_CTX_free(c);
    return ok;
  }

 private:
  EVP_PKEY *key;
};
}  // namespace BearSSL
