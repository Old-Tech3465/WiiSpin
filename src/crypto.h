/* crypto.h */
#ifndef CRYPTO_H
#define CRYPTO_H
#include "common.h"
#include "sha256.h"

void hmac_sha256(const u8 *key, size_t klen, const u8 *data, size_t dlen, u8 out[32]);
void hkdf(const u8 ck[32], const u8 *ikm, size_t ikmlen, u8 (*out)[32], int count);

/* RFC8439 AEAD. nonce = Noise 64-bit counter. seal returns ct len (ptlen+16). */
size_t aead_seal(const u8 key[32], u64 nonce, const u8 *ad, size_t adlen,
                 const u8 *pt, size_t ptlen, u8 *ct);
int aead_open(const u8 key[32], u64 nonce, const u8 *ad, size_t adlen,
              const u8 *ct, size_t ctlen, u8 *pt); /* returns pt len or -1 */

void rand_init(void);            /* call after VIDEO_Init */
void rand_bytes(u8 *out, size_t n);
#endif