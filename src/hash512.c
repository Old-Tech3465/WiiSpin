#include <string.h>
#include "sha512.h"
#include "hash512.h"

void hash512(const unsigned char *data, size_t len, unsigned char out[64]) {
  SHA512_CTX c;
  sha512_init(&c);
  sha512_update(&c, data, len);
  sha512_final(&c, out);
}

void hmac_sha512(const unsigned char *key, size_t klen,
                 const unsigned char *data, size_t dlen,
                 unsigned char out[64]) {
  unsigned char k[128], ipad[128], opad[128], inner[64];
  SHA512_CTX c;

  memset(k, 0, sizeof k);
  if (klen > 128) hash512(key, klen, k);
  else if (klen) memcpy(k, key, klen);

  for (int i = 0; i < 128; i++) {
    ipad[i] = (unsigned char)(k[i] ^ 0x36);
    opad[i] = (unsigned char)(k[i] ^ 0x5c);
  }

  sha512_init(&c);
  sha512_update(&c, ipad, 128);
  sha512_update(&c, data, dlen);
  sha512_final(&c, inner);

  sha512_init(&c);
  sha512_update(&c, opad, 128);
  sha512_update(&c, inner, 64);
  sha512_final(&c, out);
}