/* crypto.c */
#include "crypto.h"
#include "monocypher.h"

void hmac_sha256(const u8 *key, size_t klen, const u8 *data, size_t dlen, u8 out[32]) {
  u8 k[64] = {0}, ipad[64], opad[64], inner[32];
  SHA256_CTX c;
  if (klen > 64) { sha256_init(&c); sha256_update(&c, key, klen); sha256_final(&c, k); }
  else memcpy(k, key, klen);
  for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }
  sha256_init(&c); sha256_update(&c, ipad, 64); sha256_update(&c, data, dlen); sha256_final(&c, inner);
  sha256_init(&c); sha256_update(&c, opad, 64); sha256_update(&c, inner, 32); sha256_final(&c, out);
}

void hkdf(const u8 ck[32], const u8 *ikm, size_t ikmlen, u8 (*out)[32], int count) {
  u8 temp[32], prev[33]; size_t plen = 0;
  hmac_sha256(ck, 32, ikm, ikmlen, temp);
  for (int i = 0; i < count; i++) {
    prev[plen] = (u8)(i + 1);
    hmac_sha256(temp, 32, prev, plen + 1, out[i]);
    memcpy(prev, out[i], 32); plen = 32;
  }
}

static void nonce12(u64 n, u8 out[12]) {
  memset(out, 0, 12);
  for (int i = 0; i < 8; i++) out[4 + i] = (u8)(n >> (8 * i));
}

static void poly_mac(const u8 pk[32], const u8 *ad, size_t adlen,
                     const u8 *ct, size_t ctlen, u8 mac[16]) {
  static const u8 zeros[16] = {0};
  u8 lens[16]; crypto_poly1305_ctx p;
  for (int i = 0; i < 8; i++) { lens[i] = (u8)((u64)adlen >> (8*i)); lens[8+i] = (u8)((u64)ctlen >> (8*i)); }
  crypto_poly1305_init(&p, pk);
  crypto_poly1305_update(&p, ad, adlen);
  crypto_poly1305_update(&p, zeros, (16 - adlen % 16) % 16);
  crypto_poly1305_update(&p, ct, ctlen);
  crypto_poly1305_update(&p, zeros, (16 - ctlen % 16) % 16);
  crypto_poly1305_update(&p, lens, 16);
  crypto_poly1305_final(&p, mac);
}

size_t aead_seal(const u8 key[32], u64 nonce, const u8 *ad, size_t adlen,
                 const u8 *pt, size_t ptlen, u8 *ct) {
  u8 n[12], zeros[32] = {0}, pk[64];
  nonce12(nonce, n);
  crypto_chacha20_ietf(pk, zeros, 32, key, n, 0);      /* block 0 -> poly key */
  crypto_chacha20_ietf(ct, pt, ptlen, key, n, 1);      /* message from block 1 */
  poly_mac(pk, ad, adlen, ct, ptlen, ct + ptlen);
  return ptlen + 16;
}

int aead_open(const u8 key[32], u64 nonce, const u8 *ad, size_t adlen,
              const u8 *ct, size_t ctlen, u8 *pt) {
  if (ctlen < 16) return -1;
  size_t ptlen = ctlen - 16;
  u8 n[12], zeros[32] = {0}, pk[64], mac[16];
  nonce12(nonce, n);
  crypto_chacha20_ietf(pk, zeros, 32, key, n, 0);
  poly_mac(pk, ad, adlen, ct, ptlen, mac);
  if (crypto_verify16(mac, ct + ptlen) != 0) return -1;
  crypto_chacha20_ietf(pt, ct, ptlen, key, n, 1);
  return (int)ptlen;
}

/* ---- DRBG: Wii homebrew has no OS entropy pool. Seed from timebase jitter
   sampled across VSyncs, then SHA-256 counter mode with periodic reseed.
   Adequate for a LAN music player; NOT a certified CSPRNG. ---- */
static u8 drbg_seed[32];
static u64 drbg_ctr;

void rand_init(void) {
  SHA256_CTX c; sha256_init(&c);
  for (int i = 0; i < 64; i++) {
    VIDEO_WaitVSync();
    u64 t = gettime(); u32 tick = gettick();
    sha256_update(&c, (u8*)&t, sizeof t);
    sha256_update(&c, (u8*)&tick, sizeof tick);
  }
  sha256_final(&c, drbg_seed);
  drbg_ctr = 0;
}

void rand_bytes(u8 *out, size_t n) {
  SHA256_CTX c; u8 block[32];
  while (n) {
    u64 ctr = ++drbg_ctr;
    sha256_init(&c);
    sha256_update(&c, drbg_seed, 32);
    sha256_update(&c, (u8*)&ctr, 8);
    sha256_final(&c, block);
    size_t take = n < 32 ? n : 32;
    memcpy(out, block, take); out += take; n -= take;
    /* reseed forward secrecy */
    u64 t = gettime();
    sha256_init(&c);
    sha256_update(&c, drbg_seed, 32); sha256_update(&c, block, 32); sha256_update(&c, (u8*)&t, 8);
    sha256_final(&c, drbg_seed);
  }
}