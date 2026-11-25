#include "paircode.h"
#include "crypto.h"

void paircode_commit(u8 out[32], const u8 nonce[32]) {
  SHA256_CTX c;
  sha256_init(&c);
  sha256_update(&c, (const u8*)"sendspin-pair-commit-v1", 23);
  sha256_update(&c, nonce, 32);
  sha256_final(&c, out);
}

void paircode_digits(char out[7], const u8 h[32],
                     const u8 nonce_a[32], const u8 nonce_b[32]) {
  SHA256_CTX c;
  u8 d[32];
  sha256_init(&c);
  sha256_update(&c, (const u8*)"sendspin-pairing-code-derive-v1", 31);
  sha256_update(&c, h, 32);
  sha256_update(&c, nonce_a, 32);
  sha256_update(&c, nonce_b, 32);
  sha256_final(&c, d);

  /* uint256_be(digest) mod 10^6, one byte at a time. rem < 10^6, so
   * rem * 256 + 255 stays well inside u32 - no bignum needed. */
  u32 rem = 0;
  for (int i = 0; i < 32; i++) rem = (rem * 256u + d[i]) % 1000000u;

  for (int i = 5; i >= 0; i--) {
    out[i] = (char)('0' + (rem % 10u));
    rem /= 10u;
  }
  out[6] = 0;
}

void paircode_sid(u8 out[61], const u8 h[32], u32 pairing_index, u32 round) {
  memcpy(out, "sendspin-pair-pake-v1", 21);
  memcpy(out + 21, h, 32);
  for (int i = 0; i < 4; i++) out[53 + i] = (u8)(pairing_index >> (8 * (3 - i)));
  for (int i = 0; i < 4; i++) out[57 + i] = (u8)(round >> (8 * (3 - i)));
}

void paircode_wrap_key(u8 out[32], const char *label,
                       const u8 *sid, size_t sid_len, const u8 isk[64]) {
  SHA256_CTX c;
  sha256_init(&c);
  sha256_update(&c, (const u8*)label, strlen(label));
  sha256_update(&c, sid, sid_len);
  sha256_update(&c, isk, 64);
  sha256_final(&c, out);
}

size_t paircode_wrap(const u8 key[32], const u8 value[32], u8 out[48]) {
  /* nonce 0 expands to twelve zero bytes, exactly as the spec requires. */
  return aead_seal(key, 0, NULL, 0, value, 32, out);
}

int paircode_unwrap(const u8 key[32], const u8 in[48], u8 out[32]) {
  return aead_open(key, 0, NULL, 0, in, 48, out) == 32 ? 0 : -1;
}